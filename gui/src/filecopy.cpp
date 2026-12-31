// Copies and moves on Linux, by the names' bytes. A copy keeps what `cp -a` keeps as far as the target can: dates,
// permissions, access lists and other attributes, links, holes, several names of one file, pipes and sockets.
#include "files.h"

#ifndef Q_OS_WIN

#include "protocol.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <limits>
#include <linux/fs.h>
#include <map>
#include <memory>
#include <string>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace Files {
namespace {

// So much at a time, between two looks whether it was cancelled.
constexpr size_t PIECE = 4 << 20;

struct Handle {
    int fd;
    explicit Handle(int fd) : fd(fd) {}
    ~Handle() { if (fd >= 0) ::close(fd); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    explicit operator bool() const { return fd >= 0; }
    // An error of the last writes can come here.
    bool close() {
        const int closing = fd;
        fd = -1;
        return ::close(closing) == 0;
    }
};

class Copier {
public:
    explicit Copier(Transfer &how) : m_how(how) { ::clock_gettime(CLOCK_REALTIME_COARSE, &m_began); }

    struct Done {
        std::string from, to;
        struct stat was;
    };
    std::vector<Done> takeDone() { return std::move(m_done); }

    // False when it had to end: cancelled, or the target takes no more. What was made is gone again then.
    bool run(const std::string &from, const std::string &to) {
        if (entry(from, to, 0)) return true;
        takeAway();
        return false;
    }

    // Removes what was copied and is still as it was then: what came or changed since stays.
    static bool removeSources(const std::vector<Done> &done) {
        bool all = true;
        for (auto at = done.rbegin(); at != done.rend(); ++at) {
            struct stat now;
            if (::lstat(at->from.c_str(), &now) != 0) continue;
            const bool same = now.st_dev == at->was.st_dev && now.st_ino == at->was.st_ino &&
                              (S_ISDIR(now.st_mode) || (now.st_size == at->was.st_size && now.st_mtim.tv_sec == at->was.st_mtim.tv_sec &&
                                                        now.st_mtim.tv_nsec == at->was.st_mtim.tv_nsec));
            all = same && (S_ISDIR(now.st_mode) ? ::rmdir(at->from.c_str()) : ::unlink(at->from.c_str())) == 0 && all;
        }
        return all;
    }

    // Whether somebody wrote to a copy since it was made. It has the date of its original, which some drives round.
    bool written(const Done &at) const {
        struct stat now;
        if (S_ISDIR(at.was.st_mode) || ::lstat(at.to.c_str(), &now) != 0) return false;
        const auto after = [](const timespec &a, const timespec &b) { return a.tv_sec != b.tv_sec ? a.tv_sec > b.tv_sec : a.tv_nsec > b.tv_nsec; };
        return !after(m_began, now.st_mtim) && (after(now.st_mtim, at.was.st_mtim) || now.st_size != at.was.st_size);
    }

    void takeAway() {
        for (const Done &at : m_done)
            if (S_ISDIR(at.was.st_mode)) ::fchmodat(AT_FDCWD, at.to.c_str(), 0700, AT_SYMLINK_NOFOLLOW);  // it may be one nothing can be taken out of
        for (auto at = m_done.rbegin(); at != m_done.rend(); ++at)
            if (S_ISDIR(at->was.st_mode)) ::rmdir(at->to.c_str());
            else if (!written(*at)) ::unlink(at->to.c_str());
    }

private:
    static QString shownName(const std::string &path) {
        return shown(ev::decodePath(QByteArray::fromStdString(path.substr(path.rfind('/') + 1))));
    }

    // Why one was not made, where what the kernel says would tell nobody anything: FAT, exFAT and NTFS hold less.
    bool refused(const std::string &from, int why, const char *what = nullptr) {
        const char *text = what && (why == EPERM || why == EOPNOTSUPP || why == ENOSYS) ? what
                           : why == EINVAL || why == EILSEQ ? "the drive takes no such name"
                           : why == ENAMETOOLONG            ? "the name is too long for the drive"
                           : why == EEXIST                  ? "the drive takes the name for one that is there already"
                                                            : nullptr;
        if (!text) return leave(from, why);
        m_how.leftOut << shownName(from) + QStringLiteral(": ") + QString::fromLatin1(text);
        return true;
    }

    // Why one was not copied. The rest goes on, unless the target takes nothing any more.
    bool leave(const std::string &from, int why) {
        const QString text = shownName(from) + QStringLiteral(": ") + QString::fromLocal8Bit(std::strerror(why));
        if (why == ENOSPC || why == EDQUOT || why == EROFS || why == EIO) {
            m_how.error = text;
            return false;
        }
        m_how.leftOut << text;
        return true;
    }

    bool entry(const std::string &from, const std::string &to, int depth) {
        struct stat at;
        if (::lstat(from.c_str(), &at) != 0) return leave(from, errno);
        if (depth > 2000) return leave(from, ELOOP);
        const auto key = std::make_pair(at.st_dev, at.st_ino);
        if (!S_ISDIR(at.st_mode) && at.st_nlink > 1) {
            const auto first = m_names.find(key);
            if (first != m_names.end() && ::link(first->second.c_str(), to.c_str()) == 0) {
                m_done.push_back({from, to, at});
                return true;
            }
        }
        if (S_ISREG(at.st_mode)) {
            if (!file(from, to, at)) return false;
        } else if (S_ISDIR(at.st_mode)) {
            return folder(from, to, at, depth);
        } else if (S_ISLNK(at.st_mode)) {
            std::vector<char> target(PATH_MAX);
            const ssize_t length = ::readlink(from.c_str(), target.data(), target.size());
            if (length < 0) return leave(from, errno);
            if (::symlink(std::string(target.data(), static_cast<size_t>(length)).c_str(), to.c_str()) != 0) return refused(from, errno, "the drive has no links");
            const timespec times[2] = {at.st_atim, at.st_mtim};
            ::utimensat(AT_FDCWD, to.c_str(), times, AT_SYMLINK_NOFOLLOW);
            m_done.push_back({from, to, at});
        } else {
            // A pipe or a socket; a device only root may make.
            if (::mknod(to.c_str(), at.st_mode, at.st_rdev) != 0) return refused(from, errno, "the drive has no pipes, sockets or devices");
            const timespec times[2] = {at.st_atim, at.st_mtim};
            ::utimensat(AT_FDCWD, to.c_str(), times, AT_SYMLINK_NOFOLLOW);
            m_done.push_back({from, to, at});
        }
        if (at.st_nlink > 1 && !m_done.empty() && m_done.back().from == from) m_names.emplace(key, to);
        return true;
    }

    bool folder(const std::string &from, const std::string &to, const struct stat &at, int depth) {
        Handle in(::open(from.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (!in) return leave(from, errno);
        if (::mkdir(to.c_str(), 0700) != 0) return refused(from, errno);
        m_done.push_back({from, to, at});
        // All names first: the copy may be made in a folder that is being read.
        std::vector<std::string> names;
        if (DIR *list = ::fdopendir(::dup(in.fd))) {
            errno = 0;
            while (const dirent *e = ::readdir(list))
                if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0) names.emplace_back(e->d_name);
            const int why = errno;
            ::closedir(list);
            if (why != 0 && !leave(from, why)) return false;
        }
        for (const std::string &name : names)
            if (!entry(from + '/' + name, to + '/' + name, depth + 1)) return false;
        const Handle out(::open(to.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (out) same(in.fd, out.fd, at);
        return true;
    }

    bool file(const std::string &from, const std::string &to, const struct stat &at) {
        const Handle in(::open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
        if (!in) return leave(from, errno);
        struct stat opened;
        if (::fstat(in.fd, &opened) != 0 || opened.st_ino != at.st_ino || opened.st_dev != at.st_dev) return leave(from, ESTALE);
        Handle out(::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (!out) return refused(from, errno);
        int why = contents(from, in.fd, out.fd, at.st_size);
        if (why == 0) {
            same(in.fd, out.fd, at);
            if (!out.close()) why = errno;
        }
        if (why == 0) {
            m_done.push_back({from, to, at});
            return true;
        }
        ::unlink(to.c_str());
        if (why == ECANCELED) {
            m_how.cancelled = true;
            return false;
        }
        if (why == EFBIG) {
            m_how.leftOut << shownName(from) + QStringLiteral(": too large for the drive");
            return true;
        }
        if (why > 0) return leave(from, why);
        // The rest of a damaged drive may still be readable.
        m_how.leftOut << shownName(from) + QStringLiteral(": ") + QString::fromLocal8Bit(std::strerror(-why));
        return true;
    }

    // What went wrong, 0 for nothing, less than 0 when it was reading.
    int contents(const std::string &from, int in, int out, off_t size) {
        const QString name = m_how.step ? shownName(from) : QString();
        if (m_how.step && !m_how.step(name, 0, size)) return ECANCELED;
        if (::ioctl(out, FICLONE, in) == 0) return 0;  // the same file system can share it
        std::vector<char> buffer;
        bool kernel = true;  // it can copy without the bytes coming here
        off_t at = 0, end = 0;
        // Until it ends, not for as long as it was: it may grow meanwhile, and some report no size.
        for (;;) {
            if (m_how.step && !m_how.step(name, at, size)) return ECANCELED;
            if (at >= end) {
                // The next part with something in it; the holes stay holes.
                const off_t data = ::lseek(in, at, SEEK_DATA);
                if (data < 0 && errno == ENXIO) {
                    const off_t whole = ::lseek(in, 0, SEEK_END);
                    return whole >= 0 && ::ftruncate(out, whole) == 0 ? 0 : errno;
                }
                const off_t hole = data < 0 ? -1 : ::lseek(in, data, SEEK_HOLE);
                if (hole > data) {
                    at = data;
                    end = hole;
                } else {
                    end = std::numeric_limits<off_t>::max();  // it knows of no holes
                }
            }
            const size_t piece = static_cast<size_t>(std::min<off_t>(end - at, PIECE));
            ssize_t moved = -1;
            if (kernel) {
                off_t source = at, target = at;
                moved = ::copy_file_range(in, &source, out, &target, piece, 0);
                // Some answer nothing for a file that has something (those of /proc): it is read then.
                if (moved <= 0) {
                    if (moved < 0 && (errno == ENOSPC || errno == EDQUOT)) return errno;
                    kernel = false;
                }
            }
            if (!kernel) {
                buffer.resize(1 << 20);
                moved = ::pread(in, buffer.data(), std::min(piece, buffer.size()), at);
                if (moved < 0 && errno == EINTR) continue;
                if (moved < 0) return -errno;
                for (ssize_t written = 0; written < moved;) {
                    const ssize_t n = ::pwrite(out, buffer.data() + written, static_cast<size_t>(moved - written), at + written);
                    if (n < 0 && errno != EINTR) return errno;
                    if (n > 0) written += n;
                }
            }
            if (moved == 0) return 0;
            at += moved;
        }
    }

    // Gives the copy what the original has beside its contents. What the target does not know is left.
    static void same(int in, int out, const struct stat &at) {
        const ssize_t length = ::flistxattr(in, nullptr, 0);
        if (length > 0) {
            std::vector<char> names(static_cast<size_t>(length)), value;
            const ssize_t got = ::flistxattr(in, names.data(), names.size());
            for (ssize_t n = 0; n < got; n += static_cast<ssize_t>(std::strlen(&names[static_cast<size_t>(n)])) + 1) {
                const char *name = &names[static_cast<size_t>(n)];
                const ssize_t size = ::fgetxattr(in, name, nullptr, 0);
                if (size < 0) continue;
                value.resize(static_cast<size_t>(size) + 1);
                const ssize_t read = ::fgetxattr(in, name, value.data(), value.size());
                if (read >= 0) ::fsetxattr(out, name, value.data(), static_cast<size_t>(read), 0);
            }
        }
        // It belongs to who copies it. A file of somebody else must not run with the rights of that one because of a
        // bit meant for its owner.
        const bool group = ::fchown(out, static_cast<uid_t>(-1), at.st_gid) == 0;
        mode_t mode = at.st_mode & 07777;
        if (at.st_uid != ::geteuid()) mode &= ~static_cast<mode_t>(S_ISUID);
        if (!group) mode &= ~static_cast<mode_t>(S_ISGID);
        ::fchmod(out, mode);
        const timespec times[2] = {at.st_atim, at.st_mtim};
        ::futimens(out, times);
    }

    Transfer &m_how;
    timespec m_began{};
    std::vector<Done> m_done;
    std::map<std::pair<dev_t, ino_t>, std::string> m_names;
};

std::string name(const QString &path) { return ev::encodePath(path).toStdString(); }

}  // namespace

bool rename(const QString &from, const QString &to) {
    if (::syscall(SYS_renameat2, AT_FDCWD, name(from).c_str(), AT_FDCWD, name(to).c_str(), RENAME_NOREPLACE) == 0) return true;
    if (errno == EXDEV) return false;
    // Another spelling of the same name where case makes no difference, which Qt knows how to change; or a file system
    // that cannot be told not to replace anything.
    if (!isOdd(from) && !isOdd(to)) return QFile::rename(from, to);
    return (errno == EINVAL || errno == ENOSYS) && !taken(to) && ::rename(name(from).c_str(), name(to).c_str()) == 0;
}

bool copy(const QString &from, const QString &to, Transfer *how) {
    Transfer own;
    Transfer &told = how ? *how : own;
    if (taken(to)) return false;
    return Copier(told).run(name(from), name(to)) && taken(to);
}

struct Originals::Kept {
    struct Move {
        dev_t drive;
        QString from;
        std::vector<Copier::Done> done;
    };
    std::vector<Move> moves;
    // A folder on each drive, opened before anything was written: errors since then are reported by it.
    std::map<dev_t, std::shared_ptr<Handle>> drives;
};
Originals::Originals() : m_kept(std::make_unique<Kept>()) {}
Originals::~Originals() = default;

QStringList Originals::remove(const Transfer &how) {
    QStringList stayed;
    for (const auto &[drive, folder] : m_kept->drives) {
        if (std::none_of(m_kept->moves.begin(), m_kept->moves.end(), [drive = drive](const Kept::Move &one) { return one.drive == drive; })) continue;
        // In a thread of its own, which is left behind when the drive never answers.
        struct State { std::atomic<bool> ended = false; int why = 0; };
        const auto state = std::make_shared<State>();
        std::thread([state, folder = folder] {
            if (::syncfs(folder->fd) != 0 && errno != ENOSYS) state->why = errno;
            state->ended = true;
        }).detach();
        std::chrono::steady_clock::time_point cancelled{};
        while (!state->ended) {
            const auto now = std::chrono::steady_clock::now();
            if (cancelled == decltype(cancelled){} && how.step && !how.step(QStringLiteral("Writing to the drive"), 0, 0)) cancelled = now;
            if (cancelled != decltype(cancelled){} && now - cancelled > std::chrono::seconds(10)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const bool ended = state->ended;
        for (const Kept::Move &one : m_kept->moves) {
            if (one.drive != drive) continue;
            const QString name = shown(QFileInfo(one.from).fileName());
            if (!ended) stayed << name + QStringLiteral(": copied, but not known to be on the drive yet; the original stays");
            else if (state->why != 0) stayed << name + QStringLiteral(": the drive failed to write the copy (%1); the original stays").arg(QString::fromLocal8Bit(std::strerror(state->why)));
            else if (!Copier::removeSources(one.done)) stayed << name + QStringLiteral(": copied, but the original could not be removed");
        }
    }
    *m_kept = {};
    return stayed;
}

bool move(const QString &from, const QString &to, Transfer *how) {
    if (taken(to)) return false;
    if (rename(from, to)) return true;
    struct stat one, other;
    const std::string source = name(from), target = name(to), folder = target.substr(0, std::max<size_t>(target.rfind('/'), 1));
    // On the same file system it failed for a reason that a copy does not change. (Parts of a btrfs volume count as others.)
    if (::lstat(source.c_str(), &one) != 0 || ::stat(folder.c_str(), &other) != 0) return false;
    if (one.st_dev == other.st_dev && ::syscall(SYS_renameat2, AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) != 0 && errno != EXDEV) return false;
    Transfer own;
    Transfer &told = how ? *how : own;
    Originals here;
    Originals::Kept &kept = told.originals ? *told.originals->m_kept : *here.m_kept;
    std::shared_ptr<Handle> &drive = kept.drives[other.st_dev];
    if (!drive) drive = std::make_shared<Handle>(::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (!*drive) {
        kept.drives.erase(other.st_dev);
        return false;
    }
    Copier copier(told);
    if (!copier.run(source, target)) return false;
    if (!told.leftOut.isEmpty()) {
        // Half of it here and half there would be worse.
        copier.takeAway();
        told.error = told.leftOut.first();
        told.leftOut.clear();
        return false;
    }
    kept.moves.push_back({other.st_dev, from, copier.takeDone()});
    if (!told.originals) told.leftOut << here.remove(told);
    return true;
}

}  // namespace Files

#endif

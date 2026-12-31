/* Everything SDK functions for Linux over the Everywhere service's socket (protocol: crates/everywhere-core/src/proto.rs).
 * Not thread safe, as the Windows SDK is not: one search state and one result list per process. */
#define _GNU_SOURCE
#include "Everything.h"

#include <errno.h>
#ifdef __GLIBC__
#include <langinfo.h>
#endif
#include <locale.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wctype.h>

#define SOCKET_PATH "/run/everywhere/everywhere.sock"
#define MAX_ROWS 5000u
#define MAX_RESPONSE (64u << 20)
#define FLAG_DIR 1
#define ATTR_DIRECTORY 0x10
/* `Request::Hashes`: the most rows one may ask for, and its two run history numbers. */
#define MAX_NUMBERS 256u
#define RUN_COUNT 7
#define DATE_RUN 8

struct result {
    uint8_t flags;
    uint64_t size;
    /* `recent`: when the service's index last added or changed the entry (Everything's "date recently changed"). */
    int64_t modified, created, accessed, recent;
    uint32_t attrs;
    char *path;  /* the full path */
    char *name;  /* inside path */
    char *folder;
    char *ext;
    /* The wide forms, made when first asked for and kept with the row: as in the SDK, a returned string stays valid
       until the next query or reset. */
    wchar_t *wname, *wfolder, *wext;
    /* The highlighted name, path and full path (see `highlighted`), made and kept the same way. */
    char *marked[3];
    wchar_t *wmarked[3];
    /* From the caller's run history, when the query asked for them. */
    uint32_t run_count;
    int64_t date_run;
};

static struct {
    char *search;
    wchar_t *search_w;
    int match_path, match_case, whole_word, regex;
    DWORD max, offset, sort, request_flags, reply_id, last_error;
    HWND reply_window;
} st = {NULL, NULL, 0, 0, 0, 0, 0xffffffffu, 0, EVERYTHING_SORT_NAME_ASCENDING,
        EVERYTHING_REQUEST_FILE_NAME | EVERYTHING_REQUEST_PATH, 0, EVERYTHING_OK, NULL};

static struct result *results;
static size_t result_count;
static uint64_t total_results;
static uint64_t total_folders;  /* how many of total_results are folders */
static DWORD listed_sort, listed_flags;
/* What the listed results were searched with, for the highlighted strings. */
static char *listed_search;
static int listed_case, listed_paths;

static void clear_results(void) {
    for (size_t i = 0; i < result_count; i++) {
        free(results[i].path);
        free(results[i].name);
        free(results[i].folder);
        free(results[i].ext);
        free(results[i].wname);
        free(results[i].wfolder);
        free(results[i].wext);
        for (int k = 0; k < 3; k++) {
            free(results[i].marked[k]);
            free(results[i].wmarked[k]);
        }
    }
    free(results);
    free(listed_search);
    listed_search = NULL;
    results = NULL;
    result_count = 0;
    total_results = 0;
    total_folders = 0;
}

static int read_all(int fd, void *buf, size_t n) {
    uint8_t *p = buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int write_all(int fd, const void *buf, size_t n) {
    const uint8_t *p = buf;
    while (n) {
        ssize_t r = send(fd, p, n, MSG_NOSIGNAL); /* a service that went away is an error, not a signal that ends the program */
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

#ifdef EVERYTHING_FUZZ
/* The fuzz harness (fuzz/sdk_response.c) answers in place of the service. */
int everything_fuzz_connect(void);
static int connect_service(void) { return everything_fuzz_connect(); }
#else
static int connect_service(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    const char *path = secure_getenv("EVERYWHERE_SOCKET");
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path && *path ? path : SOCKET_PATH, sizeof addr.sun_path - 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}
#endif

/* One request and its answer, on a connection of its own. Returns the response body (malloc) or NULL. */
static uint8_t *exchange(int fd, const uint8_t *req, size_t len, size_t *out_len) {
    uint8_t head[4] = {len & 255, (len >> 8) & 255, (len >> 16) & 255, (len >> 24) & 255};
    if (write_all(fd, head, 4) || write_all(fd, req, len) || read_all(fd, head, 4)) return NULL;
    size_t n = head[0] | head[1] << 8 | head[2] << 16 | (size_t)head[3] << 24;
    if (n == 0 || n > MAX_RESPONSE) return NULL;
    uint8_t *body = malloc(n);
    if (!body || read_all(fd, body, n)) {
        free(body);
        return NULL;
    }
    *out_len = n;
    return body;
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

static void put32(uint8_t *p, uint32_t v) {
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

static char *dupn(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (d) {
        memcpy(d, s, n);
        d[n] = 0;
    }
    return d;
}

/* Fills name, folder and extension from the full path. */
static int split(struct result *r, const char *path, size_t n) {
    r->path = dupn(path, n);
    const char *slash = memrchr(path, '/', n);
    size_t at = slash ? (size_t)(slash - path) : 0;
    const char *name = slash ? slash + 1 : path;
    size_t name_len = n - (slash ? at + 1 : 0);
    r->name = dupn(name, name_len);
    r->folder = dupn(path, slash ? (at ? at : 1) : 0);
    const char *dot = r->flags & FLAG_DIR ? NULL : memrchr(name, '.', name_len);
    r->ext = dupn(dot && dot != name ? dot + 1 : "", dot && dot != name ? name_len - (size_t)(dot - name) - 1 : 0);
    return r->path && r->name && r->folder && r->ext ? 0 : -1;
}

static void sdk_sort(DWORD sort, uint8_t *code, int *descending) {
    /* Per pair of SDK sorts: name, path, size, extension, type name (by name), created, modified, attributes, file
       list name (by name), run count, recently changed, accessed, date run; the service's sort codes. */
    static const uint8_t by_pair[] = {0, 1, 2, 4, 0, 5, 3, 8, 0, 23, 19, 6, 24};
    DWORD pair = sort >= 1 && sort <= 26 ? (sort - 1) / 2 : 0;
    *code = by_pair[pair];
    *descending = sort >= 1 && sort <= 26 && (sort - 1) % 2 == 1;
}

/* Tells the service how the caller's locale writes dates, which it cannot see: whether 3/4/2026 is April 3, and the first
   day of the week, 0 for Monday (`Request::Dates`; `locale_dates` in everywhere-sys does the same). */
static void send_dates(int fd) {
#if defined __GLIBC__ && !defined EVERYTHING_FUZZ
    locale_t locale = newlocale(LC_TIME_MASK, "", (locale_t)0);
    if (!locale) return;
    int day_first = 0;
    for (const char *p = nl_langinfo_l(D_FMT, locale); *p; p++) {
        if (*p != '%') continue;
        do p++; while (*p && strchr("-_0EO", *p));
        if (!*p) break;
        if (!strchr("deDFmbBh", *p)) continue;
        day_first = *p == 'd' || *p == 'e';
        break;
    }
    /* The days are counted from the weekday of a reference date, a Sunday or Monday December 1, 1997. */
    int from = (uint32_t)(uintptr_t)nl_langinfo_l(_NL_TIME_WEEK_1STDAY, locale) == 19971201 ? 0 : 6;
    int first = *nl_langinfo_l(_NL_TIME_FIRST_WEEKDAY, locale);
    int week = (from + (first >= 1 && first <= 7 ? first : 1) - 1) % 7;
    freelocale(locale);
    if (!day_first && !week) return;
    uint8_t req[3] = {21, (uint8_t)day_first, (uint8_t)week};
    size_t n;
    free(exchange(fd, req, sizeof req, &n));
#else
    (void)fd;
#endif
}

/* A new search and its first `limit` rows: the answer's body, or NULL. */
static uint8_t *search_once(int fd, const char *query, uint8_t flags, uint8_t code, int32_t utc_offset, uint32_t limit,
                            size_t *n) {
    size_t qlen = strlen(query);
    uint8_t *req = malloc(16 + qlen);
    if (!req) return NULL;
    req[0] = 1;
    req[1] = flags | 8;
    req[2] = code;
    req[3] = 0;
    put32(req + 4, (uint32_t)utc_offset);
    put32(req + 8, 0);
    put32(req + 12, limit);
    memcpy(req + 16, query, qlen);
    uint8_t *body = exchange(fd, req, 16 + qlen, n);
    free(req);
    return body;
}

/* The start of a search's answer: how many entries match and how many rows follow, which begin at *p. */
static int read_head(const uint8_t *body, size_t n, size_t *p, uint64_t *total, uint32_t *count) {
    /* total, version, selection ranges, rows */
    if (n < 21 || body[0] != 1) return -1;
    *total = le64(body + 1);
    uint32_t ranges = le32(body + 17);
    if (ranges > (n - 21) / 8) return -1;
    *p = 21 + (size_t)ranges * 8;
    if (n - *p < 4) return -1;
    *count = le32(body + *p);
    *p += 4;
    return 0;
}

/* The row at *p, which moves on to the next one. `path` points into the answer. */
static int read_row(const uint8_t *body, size_t n, size_t *p, struct result *r, const char **path, uint32_t *path_len) {
    const uint8_t *at = body + *p;
    if (n - *p < 61) return -1;
    memset(r, 0, sizeof *r);
    r->flags = at[0];
    r->size = le64(at + 1);
    r->modified = (int64_t)le64(at + 9);
    r->created = (int64_t)le64(at + 17);
    r->accessed = (int64_t)le64(at + 25);
    r->recent = (int64_t)le64(at + 41);
    r->attrs = le32(at + 49);
    uint32_t props = le32(at + 53);
    *p += 57;
    if (props != 0xffffffffu) {
        if (props > n - *p) return -1;
        *p += props;
    }
    if (n - *p < 4) return -1;
    *path_len = le32(body + *p);
    *p += 4;
    if (*path_len > n - *p) return -1;
    *path = (const char *)body + *p;
    *p += *path_len;
    return 0;
}

/* An answer to `Request::Hashes` with numbers: at most `want` of them, 0 where the entry has none. How many, or -1. */
static int read_numbers(const uint8_t *body, size_t n, uint64_t *out, uint32_t want) {
    if (n < 5 || body[0] != 5) return -1;
    uint32_t count = le32(body + 1);
    if (count > want) return -1;
    size_t p = 5;
    for (uint32_t i = 0; i < count; i++) {
        if (p >= n) return -1;
        size_t len = body[p++];
        if (len > n - p) return -1;
        out[i] = len == 8 ? le64(body + p) : 0;
        p += len;
    }
    return (int)count;
}

/* One number (`RUN_COUNT` or `DATE_RUN`) for each of `want` (at most `MAX_NUMBERS`) rows of the connection's search. */
static int ask_numbers(int fd, uint8_t kind, uint32_t offset, uint32_t want, uint64_t *out) {
    uint8_t req[10] = {4, kind};
    put32(req + 2, offset);
    put32(req + 6, want);
    size_t n = 0;
    uint8_t *body = exchange(fd, req, sizeof req, &n);
    int count = body ? read_numbers(body, n, out, want) : -1;
    free(body);
    return count;
}

/* The run history of the last `count` results, which are the rows from `offset` of the connection's search. */
static int fill_runs(int fd, uint32_t offset, uint32_t count, DWORD wanted) {
    struct result *rows = results + (result_count - count);
    uint64_t numbers[MAX_NUMBERS];
    for (uint32_t done = 0; done < count;) {
        uint32_t want = count - done < MAX_NUMBERS ? count - done : MAX_NUMBERS;
        if (wanted & EVERYTHING_REQUEST_RUN_COUNT) {
            if (ask_numbers(fd, RUN_COUNT, offset + done, want, numbers) != (int)want) return -1;
            for (uint32_t i = 0; i < want; i++) rows[done + i].run_count = (uint32_t)numbers[i];
        }
        if (wanted & EVERYTHING_REQUEST_DATE_RUN) {
            if (ask_numbers(fd, DATE_RUN, offset + done, want, numbers) != (int)want) return -1;
            for (uint32_t i = 0; i < want; i++) rows[done + i].date_run = (int64_t)numbers[i];
        }
        done += want;
    }
    return 0;
}

/* How many entries a search finds, without any rows: one request with no room for results. */
static int count_only(int fd, const char *query, uint8_t flags, uint8_t code, int32_t utc_offset, uint64_t *total) {
    size_t n = 0;
    uint8_t *body = search_once(fd, query, flags, code, utc_offset, 0, &n);
    int ok = body && body[0] == 1 && n >= 9;
    if (ok) *total = le64(body + 1);
    free(body);
    return ok ? 0 : -1;
}

static BOOL run_query(void) {
    clear_results();
    st.last_error = EVERYTHING_OK;
    int fd = connect_service();
    if (fd < 0) {
        st.last_error = EVERYTHING_ERROR_IPC;
        return FALSE;
    }
    send_dates(fd);
    uint8_t code;
    int descending;
    sdk_sort(st.sort, &code, &descending);
    const char *query = st.search ? st.search : "";
    size_t qlen = strlen(query);
    if (qlen > 60000) {
        close(fd);
        st.last_error = EVERYTHING_ERROR_INVALIDPARAMETER;
        return FALSE;
    }
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    int32_t utc_offset = (int32_t)local.tm_gmtoff;
    uint8_t flags = (st.match_case ? 1 : 0) | (st.match_path ? 2 : 0) | (descending ? 4 : 0) | (st.whole_word ? 16 : 0) |
                    (st.regex ? 32 : 0);
    /* 0xffffffff asks for all. As in Everything, the offset counts in the most results (max 2, offset 1 gives one). */
    uint64_t wanted = st.max == 0xffffffffu ? st.max : (st.max > st.offset ? st.max - st.offset : 0);
    uint64_t next = st.offset;
    int first = 1, tries = 0;
    uint64_t list = 0;
    BOOL ok = TRUE;
    size_t capacity = 0;
    for (;;) {
        uint64_t left = wanted == 0xffffffffu ? MAX_ROWS : wanted - (next - st.offset);
        uint32_t limit = left < MAX_ROWS ? (uint32_t)left : MAX_ROWS;
        if (!first && limit == 0) break;
        uint8_t *req = malloc(17 + qlen);
        if (!req) {
            ok = FALSE;
            st.last_error = EVERYTHING_ERROR_MEMORY;
            break;
        }
        req[0] = 1;
        req[1] = flags | (first ? 8 : 0);
        req[2] = code;
        req[3] = 0;
        put32(req + 4, (uint32_t)utc_offset);
        put32(req + 8, (uint32_t)next);
        put32(req + 12, limit);
        memcpy(req + 16, query, qlen);
        size_t n = 0;
        uint8_t *body = exchange(fd, req, 16 + qlen, &n);
        free(req);
        if (!body || body[0] != 1) {
            free(body);
            ok = FALSE;
            st.last_error = EVERYTHING_ERROR_IPC;
            break;
        }
        size_t p;
        uint32_t count;
        if (read_head(body, n, &p, &total_results, &count)) goto bad;
        /* The index can be replaced between two answers, and then this one is of another list: all is asked again. */
        if (first) list = le64(body + 9);
        if (le64(body + 9) != list) goto again;
        for (uint32_t i = 0; i < count; i++) {
            struct result r;
            const char *path;
            uint32_t plen;
            if (read_row(body, n, &p, &r, &path, &plen)) goto bad;
            if (result_count == capacity) {
                capacity = capacity ? capacity * 2 : 256;
                struct result *grown = realloc(results, capacity * sizeof *results);
                if (!grown) goto bad;
                results = grown;
            }
            if (split(&r, path, plen)) goto bad;
            results[result_count++] = r;
        }
        if (count && fill_runs(fd, (uint32_t)next, count, st.request_flags)) goto again;
        free(body);
        first = 0;
        next += count;
        if (count == 0 || next >= total_results || (wanted != 0xffffffffu && next - st.offset >= wanted)) break;
        continue;
    again:
        if (++tries < 3) {
            free(body);
            clear_results();
            first = 1;
            next = st.offset;
            capacity = 0;
            continue;
        }
    bad:
        free(body);
        ok = FALSE;
        st.last_error = EVERYTHING_ERROR_IPC;
        break;
    }
    /* The folders among all the matches: counted from the rows when they are all here, else by asking for the folders
       among the same search. */
    if (ok) {
        uint64_t folders = 0;
        for (size_t i = 0; i < result_count; i++) folders += (results[i].flags & FLAG_DIR) != 0;
        if (result_count != total_results) {
            char *folder_query = malloc(qlen + 11);
            if (!folder_query) {
                ok = FALSE;
                st.last_error = EVERYTHING_ERROR_MEMORY;
            } else {
                memcpy(folder_query, "folder: <", 9);
                memcpy(folder_query + 9, query, qlen);
                memcpy(folder_query + 9 + qlen, ">", 2);
                if (count_only(fd, folder_query, flags & ~4, code, utc_offset, &folders)) {
                    ok = FALSE;
                    st.last_error = EVERYTHING_ERROR_IPC;
                }
                free(folder_query);
            }
        }
        total_folders = folders;
    }
    close(fd);
    listed_sort = st.sort;
    listed_flags = st.request_flags;
    /* A regular expression has no plain text to mark. */
    listed_search = dupn(query, st.regex ? 0 : qlen);
    listed_case = st.match_case;
    listed_paths = st.match_path || strpbrk(query, "/\\");
    return ok;
}

/* The results the caller sees number from 0 at the offset, as in the SDK. The total is the service's count. */
static struct result *at(DWORD index) {
    if (index >= result_count) {
        st.last_error = EVERYTHING_ERROR_INVALIDINDEX;
        return NULL;
    }
    return &results[index];
}

static void forget_search(void) {
    free(st.search);
    st.search = NULL;
    free(st.search_w);
    st.search_w = NULL;
}

static char *take_search(const char *s, size_t n) {
    forget_search();
    st.search = dupn(s, n);
    return st.search;
}

/* UTF-8 and wchar_t (UTF-32 on Linux) by hand, so the caller's locale is neither needed nor changed. A byte sequence
   that is not UTF-8, and a wide character that is not a Unicode scalar value, become U+FFFD. */
static wchar_t next_char(const uint8_t *p, size_t len, size_t *at) {
    size_t i = *at;
    uint32_t c = p[i];
    size_t need = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 4;
    uint32_t min = need == 1 ? 0x80 : need == 2 ? 0x800 : 0x10000;
    if (need == 4 || (need && i + need >= len)) {
        *at = i + 1;
        return 0xFFFD;
    }
    if (need) c &= 0x3F >> need;
    size_t k = 1;
    for (; k <= need && (p[i + k] & 0xC0) == 0x80; k++) c = c << 6 | (p[i + k] & 0x3F);
    if (k <= need || (need && c < min) || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) {
        *at = i + k;
        return 0xFFFD;
    }
    *at = i + need + 1;
    return (wchar_t)c;
}

static wchar_t *utf8_to_wide(const char *s) {
    size_t len = strlen(s);
    wchar_t *w = malloc((len + 1) * sizeof *w);
    if (!w) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < len;) w[o++] = next_char((const uint8_t *)s, len, &i);
    w[o] = 0;
    return w;
}

static char *wide_to_utf8(const wchar_t *w) {
    size_t len = wcslen(w);
    char *s = malloc(len * 4 + 1);
    if (!s) return NULL;
    uint8_t *o = (uint8_t *)s;
    for (size_t i = 0; i < len; i++) {
        uint32_t c = (uint32_t)w[i];
        if (c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = 0xFFFD;
        if (c < 0x80) {
            *o++ = (uint8_t)c;
        } else if (c < 0x800) {
            *o++ = (uint8_t)(0xC0 | c >> 6);
            *o++ = (uint8_t)(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            *o++ = (uint8_t)(0xE0 | c >> 12);
            *o++ = (uint8_t)(0x80 | (c >> 6 & 0x3F));
            *o++ = (uint8_t)(0x80 | (c & 0x3F));
        } else {
            *o++ = (uint8_t)(0xF0 | c >> 18);
            *o++ = (uint8_t)(0x80 | (c >> 12 & 0x3F));
            *o++ = (uint8_t)(0x80 | (c >> 6 & 0x3F));
            *o++ = (uint8_t)(0x80 | (c & 0x3F));
        }
    }
    *o = 0;
    return s;
}

void Everything_SetSearchA(LPCSTR text) { take_search(text ? text : "", text ? strlen(text) : 0); }
void Everything_SetSearchW(LPCWSTR text) {
    char *s = wide_to_utf8(text ? text : L"");
    if (s) {
        forget_search();
        st.search = s;
    }
}
LPCSTR Everything_GetSearchA(void) { return st.search ? st.search : ""; }
/* Valid until the search is set again or reset, as in the SDK. */
LPCWSTR Everything_GetSearchW(void) {
    if (!st.search_w) st.search_w = utf8_to_wide(Everything_GetSearchA());
    return st.search_w;
}
void Everything_SetMatchPath(BOOL e) { st.match_path = e != 0; }
void Everything_SetMatchCase(BOOL e) { st.match_case = e != 0; }
void Everything_SetMatchWholeWord(BOOL e) { st.whole_word = e != 0; }
void Everything_SetRegex(BOOL e) { st.regex = e != 0; }
void Everything_SetMax(DWORD v) { st.max = v; }
void Everything_SetOffset(DWORD v) { st.offset = v; }
void Everything_SetReplyWindow(HWND w) { st.reply_window = w; }
void Everything_SetReplyID(DWORD id) { st.reply_id = id; }
void Everything_SetSort(DWORD s) { st.sort = s; }
void Everything_SetRequestFlags(DWORD f) { st.request_flags = f; }
BOOL Everything_GetMatchPath(void) { return st.match_path; }
BOOL Everything_GetMatchCase(void) { return st.match_case; }
BOOL Everything_GetMatchWholeWord(void) { return st.whole_word; }
BOOL Everything_GetRegex(void) { return st.regex; }
DWORD Everything_GetMax(void) { return st.max; }
DWORD Everything_GetOffset(void) { return st.offset; }
DWORD Everything_GetLastError(void) { return st.last_error; }
HWND Everything_GetReplyWindow(void) { return st.reply_window; }
DWORD Everything_GetReplyID(void) { return st.reply_id; }
DWORD Everything_GetSort(void) { return st.sort; }
DWORD Everything_GetRequestFlags(void) { return st.request_flags; }

BOOL Everything_QueryA(BOOL wait) {
    (void)wait;  /* the reply is always waited for */
    return run_query();
}
BOOL Everything_QueryW(BOOL wait) { return Everything_QueryA(wait); }
BOOL Everything_IsQueryReply(unsigned m, size_t w, ptrdiff_t l, DWORD id) {
    (void)m;
    (void)w;
    (void)l;
    (void)id;
    return FALSE;
}

static int by_path(const void *a, const void *b) {
    const struct result *x = a, *y = b;
    int c = strcmp(x->folder, y->folder);
    return c ? c : strcmp(x->name, y->name);
}
void Everything_SortResultsByPath(void) {
    if (result_count > 1) qsort(results, result_count, sizeof *results, by_path);
}
void Everything_Reset(void) {
    clear_results();
    forget_search();
    st.match_path = st.match_case = st.whole_word = st.regex = 0;
    st.max = 0xffffffffu;
    st.offset = 0;
    st.sort = EVERYTHING_SORT_NAME_ASCENDING;
    st.request_flags = EVERYTHING_REQUEST_FILE_NAME | EVERYTHING_REQUEST_PATH;
    st.reply_id = 0;
    st.reply_window = NULL;
    st.last_error = EVERYTHING_OK;
}
void Everything_CleanUp(void) {
    clear_results();
    forget_search();
}

DWORD Everything_GetNumResults(void) { return (DWORD)result_count; }
DWORD Everything_GetNumFolderResults(void) {
    DWORD n = 0;
    for (size_t i = 0; i < result_count; i++) n += (results[i].flags & FLAG_DIR) != 0;
    return n;
}
DWORD Everything_GetNumFileResults(void) { return Everything_GetNumResults() - Everything_GetNumFolderResults(); }
DWORD Everything_GetTotResults(void) { return (DWORD)total_results; }
DWORD Everything_GetTotFolderResults(void) { return (DWORD)total_folders; }
DWORD Everything_GetTotFileResults(void) { return Everything_GetTotResults() - Everything_GetTotFolderResults(); }

BOOL Everything_IsVolumeResult(DWORD i) {
    (void)i;
    return FALSE;
}
BOOL Everything_IsFolderResult(DWORD i) {
    struct result *r = at(i);
    return r && (r->flags & FLAG_DIR);
}
BOOL Everything_IsFileResult(DWORD i) {
    struct result *r = at(i);
    return r && !(r->flags & FLAG_DIR);
}

/* The wide form of one of a row's strings, made once and kept in `slot`. */
static LPCWSTR wide_of(const char *s, wchar_t **slot) {
    if (!*slot) *slot = utf8_to_wide(s);
    return *slot;
}
static LPCSTR narrow_of(const char *s) { return s; }

LPCSTR Everything_GetResultFileNameA(DWORD i) {
    struct result *r = at(i);
    return r ? narrow_of(r->name) : NULL;
}
LPCWSTR Everything_GetResultFileNameW(DWORD i) {
    struct result *r = at(i);
    return r ? wide_of(r->name, &r->wname) : NULL;
}
LPCSTR Everything_GetResultPathA(DWORD i) {
    struct result *r = at(i);
    return r ? narrow_of(r->folder) : NULL;
}
LPCWSTR Everything_GetResultPathW(DWORD i) {
    struct result *r = at(i);
    return r ? wide_of(r->folder, &r->wfolder) : NULL;
}
LPCSTR Everything_GetResultExtensionA(DWORD i) {
    struct result *r = at(i);
    return r ? narrow_of(r->ext) : NULL;
}
LPCWSTR Everything_GetResultExtensionW(DWORD i) {
    struct result *r = at(i);
    return r ? wide_of(r->ext, &r->wext) : NULL;
}
DWORD Everything_GetResultFullPathNameA(DWORD i, LPSTR buf, DWORD size) {
    struct result *r = at(i);
    if (!r) return 0;
    size_t n = strlen(r->path);
    if (buf && size) {
        size_t c = n < size - 1 ? n : size - 1;
        memcpy(buf, r->path, c);
        buf[c] = 0;
        return (DWORD)c;
    }
    return (DWORD)n;
}
DWORD Everything_GetResultFullPathNameW(DWORD i, LPWSTR buf, DWORD size) {
    struct result *r = at(i);
    if (!r) return 0;
    wchar_t *w = utf8_to_wide(r->path);
    if (!w) return 0;
    size_t n = wcslen(w);
    if (buf && size) {
        size_t c = n < size - 1 ? n : size - 1;
        wmemcpy(buf, w, c);
        buf[c] = 0;
        n = c;
    }
    free(w);
    return (DWORD)n;
}

/* A letter without its case, for every script: by a locale of the library's own, so the caller's is not touched. */
static wchar_t fold(wchar_t c) {
    static locale_t unicode;
    if (!unicode) unicode = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
    return unicode ? (wchar_t)towlower_l((wint_t)c, unicode) : (c >= L'A' && c <= L'Z' ? c + 32 : c);
}

/* `text` with the parts the plain words of `search` match between asterisks, and an asterisk of its own doubled. As in
   the window's own SDK answers: operators, functions, wildcards and negated words mark nothing, and a quoted phrase is
   one word. The bytes of a name that is not UTF-8 stay as they are. */
static char *highlighted(const char *text, const char *search, int match_case) {
    size_t len = strlen(text), n = 0, words_len = strlen(search);
    wchar_t *chars = malloc((len + 1) * sizeof *chars);
    size_t *starts = malloc((len + 1) * sizeof *starts);
    char *marked = calloc(len + 1, 1);
    wchar_t *word = malloc((words_len + 1) * sizeof *word);
    char *out = malloc(len * 3 + 3);
    if (!chars || !starts || !marked || !word || !out) {
        free(out);
        out = NULL;
        goto done;
    }
    for (size_t i = 0; i < len; n++) {
        starts[n] = i;
        wchar_t c = next_char((const uint8_t *)text, len, &i);
        chars[n] = match_case ? c : fold(c);
    }
    starts[n] = len;
    size_t w = 0;
    int quoted = 0;
    for (size_t i = 0; i <= words_len;) {
        wchar_t c = i < words_len ? next_char((const uint8_t *)search, words_len, &i) : (i++, L'\0');
        if (c == L'"') {
            quoted = !quoted;
            continue;
        }
        if (c && (quoted || !(c == L' ' || (c >= L'\t' && c <= L'\r')))) {
            word[w++] = match_case ? c : fold(c);
            continue;
        }
        word[w] = 0;
        if (w && w <= n && !wcspbrk(word, L":*?") && !wcschr(L"!<>|", word[0])) {
            for (size_t at = 0; at + w <= n;) {
                if (wmemcmp(chars + at, word, w)) {
                    at++;
                } else {
                    memset(marked + at, 1, w);
                    at += w;
                }
            }
        }
        w = 0;
    }
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (marked[i] != (i ? marked[i - 1] : 0)) out[o++] = '*';
        memcpy(out + o, text + starts[i], starts[i + 1] - starts[i]);
        o += starts[i + 1] - starts[i];
        if (text[starts[i]] == '*') out[o++] = '*';
    }
    if (n && marked[n - 1]) out[o++] = '*';
    out[o] = 0;
done:
    free(chars);
    free(starts);
    free(marked);
    free(word);
    return out;
}

/* A row, when the query asked for what the caller wants of it. */
static struct result *asked(DWORD i, DWORD flag) {
    struct result *r = at(i);
    if (r && !(listed_flags & flag)) {
        st.last_error = EVERYTHING_ERROR_INVALIDREQUEST;
        return NULL;
    }
    return r;
}

/* 0 the name, 1 the path, 2 the full path. The folders are marked only when the search looked at paths. */
static LPCSTR marked_of(DWORD i, int which) {
    struct result *r = asked(i, (DWORD)EVERYTHING_REQUEST_HIGHLIGHTED_FILE_NAME << which);
    if (!r || r->marked[which]) return r ? r->marked[which] : NULL;
    const char *words = listed_search ? listed_search : "", *in_folders = listed_paths ? words : "";
    char *made = NULL;
    if (which == 0) {
        made = highlighted(r->name, words, listed_case);
    } else if (which == 1) {
        made = highlighted(r->folder, in_folders, listed_case);
    } else if (listed_paths || !*r->folder) {
        made = highlighted(r->path, words, listed_case);
    } else {
        char *folder = highlighted(r->folder, "", listed_case), *name = highlighted(r->name, words, listed_case);
        if (folder && name && asprintf(&made, "%s%s%s", folder, strcmp(folder, "/") ? "/" : "", name) < 0) made = NULL;
        free(folder);
        free(name);
    }
    if (!made) st.last_error = EVERYTHING_ERROR_MEMORY;
    return r->marked[which] = made;
}
static LPCWSTR wide_marked_of(DWORD i, int which) {
    LPCSTR s = marked_of(i, which);
    return s ? wide_of(s, &results[i].wmarked[which]) : NULL;
}
LPCSTR Everything_GetResultHighlightedFileNameA(DWORD i) { return marked_of(i, 0); }
LPCWSTR Everything_GetResultHighlightedFileNameW(DWORD i) { return wide_marked_of(i, 0); }
LPCSTR Everything_GetResultHighlightedPathA(DWORD i) { return marked_of(i, 1); }
LPCWSTR Everything_GetResultHighlightedPathW(DWORD i) { return wide_marked_of(i, 1); }
LPCSTR Everything_GetResultHighlightedFullPathAndFileNameA(DWORD i) { return marked_of(i, 2); }
LPCWSTR Everything_GetResultHighlightedFullPathAndFileNameW(DWORD i) { return wide_marked_of(i, 2); }

/* The service's results are the machine's own files, never a file list's. */
LPCSTR Everything_GetResultFileListFileNameA(DWORD i) { return asked(i, EVERYTHING_REQUEST_FILE_LIST_FILE_NAME) ? "" : NULL; }
LPCWSTR Everything_GetResultFileListFileNameW(DWORD i) { return asked(i, EVERYTHING_REQUEST_FILE_LIST_FILE_NAME) ? L"" : NULL; }

static BOOL filetime(int64_t v, FILETIME *out) {
    if (!out) {
        st.last_error = EVERYTHING_ERROR_INVALIDPARAMETER;
        return FALSE;
    }
    out->dwLowDateTime = (uint32_t)v;
    out->dwHighDateTime = (uint32_t)((uint64_t)v >> 32);
    return TRUE;
}
BOOL Everything_GetResultSize(DWORD i, LARGE_INTEGER *size) {
    struct result *r = at(i);
    if (!r || !size) return FALSE;
    size->QuadPart = (int64_t)r->size;
    return TRUE;
}
BOOL Everything_GetResultDateCreated(DWORD i, FILETIME *d) {
    struct result *r = at(i);
    return r && filetime(r->created, d);
}
BOOL Everything_GetResultDateModified(DWORD i, FILETIME *d) {
    struct result *r = at(i);
    return r && filetime(r->modified, d);
}
BOOL Everything_GetResultDateAccessed(DWORD i, FILETIME *d) {
    struct result *r = at(i);
    return r && filetime(r->accessed, d);
}
BOOL Everything_GetResultDateRecentlyChanged(DWORD i, FILETIME *d) {
    struct result *r = at(i);
    return r && filetime(r->recent, d);
}
DWORD Everything_GetResultRunCount(DWORD i) {
    struct result *r = asked(i, EVERYTHING_REQUEST_RUN_COUNT);
    return r ? r->run_count : 0;
}
BOOL Everything_GetResultDateRun(DWORD i, FILETIME *d) {
    struct result *r = asked(i, EVERYTHING_REQUEST_DATE_RUN);
    return r && filetime(r->date_run, d);
}
DWORD Everything_GetResultAttributes(DWORD i) {
    struct result *r = at(i);
    if (!r) return 0xffffffffu;
    return r->attrs | ((r->flags & FLAG_DIR) ? ATTR_DIRECTORY : 0);
}
DWORD Everything_GetResultListSort(void) { return listed_sort ? listed_sort : st.sort; }
DWORD Everything_GetResultListRequestFlags(void) { return listed_flags ? listed_flags : st.request_flags; }

/* The service. */
DWORD Everything_GetMajorVersion(void) { return 1; }
DWORD Everything_GetMinorVersion(void) { return 5; }
DWORD Everything_GetRevision(void) { return 0; }
DWORD Everything_GetBuildNumber(void) { return 0; }
DWORD Everything_GetTargetMachine(void) { return EVERYTHING_TARGET_MACHINE_X64; }
BOOL Everything_IsAdmin(void) { return geteuid() == 0; }
BOOL Everything_IsAppData(void) { return FALSE; }

/* A request the service answers with `answer` when it did it (4: done). */
static BOOL request(const uint8_t *req, size_t len, uint8_t answer) {
    int fd = connect_service();
    if (fd < 0) {
        st.last_error = EVERYTHING_ERROR_IPC;
        return FALSE;
    }
    size_t n = 0;
    uint8_t *body = exchange(fd, req, len, &n);
    close(fd);
    BOOL ok = body && body[0] == answer;
    st.last_error = ok ? EVERYTHING_OK : (body ? EVERYTHING_ERROR_INVALIDCALL : EVERYTHING_ERROR_IPC);
    free(body);
    return ok;
}
static BOOL simple_request(uint8_t kind) { return request(&kind, 1, 4); }
BOOL Everything_SaveDB(void) { return simple_request(17); }
BOOL Everything_RebuildDB(void) { return simple_request(12); }
BOOL Everything_UpdateAllFolderIndexes(void) { return simple_request(12); }
BOOL Everything_IsDBLoaded(void) {
    int fd = connect_service();
    if (fd < 0) {
        st.last_error = EVERYTHING_ERROR_IPC;
        return FALSE;
    }
    uint8_t status = 2; /* Request::Status */
    size_t n = 0;
    uint8_t *body = exchange(fd, &status, 1, &n);
    close(fd);
    BOOL ok = body && body[0] == 2 && n >= 9 && le64(body + 1) > 0;
    free(body);
    return ok;
}

/* The run history: the service keeps one for each account. */
static BOOL set_run_count(const char *path, DWORD count) {
    size_t len = strlen(path);
    uint8_t *req = malloc(9 + len);
    if (!req) {
        st.last_error = EVERYTHING_ERROR_MEMORY;
        return FALSE;
    }
    req[0] = 11; /* Request::SetRunCount */
    put32(req + 1, (uint32_t)len);
    memcpy(req + 5, path, len);
    put32(req + 5 + len, count);
    BOOL ok = request(req, 9 + len, 4);
    free(req);
    return ok;
}

/* Searches the connection for one file by its full path and gives its row: 1, 0 when the index does not have it, or -1. */
static int find_file(int fd, const char *path, uint32_t *row) {
    const char *name = strrchr(path, '/') + 1;
    size_t len = strlen(path), folder_len = (size_t)(name - path) - 1;
    if (!*name) return 0;
    /* A quote in a name is written `&quot:` in a search. */
    char *query = malloc(len * 6 + 32), *o = query;
    if (!query) return -1;
    o = stpcpy(o, "wfn:\"");
    for (const char *c = name; *c; c++) o = *c == '"' ? stpcpy(o, "&quot:") : (*o = *c, o + 1);
    o = stpcpy(o, "\" parent:\"");
    if (!folder_len) *o++ = '/';
    for (size_t i = 0; i < folder_len; i++) o = path[i] == '"' ? stpcpy(o, "&quot:") : (*o = path[i], o + 1);
    strcpy(o, "\"");
    size_t n = 0, p;
    uint8_t *body = search_once(fd, query, 8, 0, 0, 100, &n);
    free(query);
    uint64_t total;
    uint32_t count;
    int found = body && !read_head(body, n, &p, &total, &count) ? 0 : -1;
    for (uint32_t i = 0; !found && i < count; i++) {
        struct result r;
        const char *at;
        uint32_t at_len;
        if (read_row(body, n, &p, &r, &at, &at_len)) {
            found = -1;
        } else if (at_len == len && !memcmp(at, path, len)) {
            *row = i;
            found = 1;
        }
    }
    free(body);
    return found;
}

/* A file's run count, after adding one opening to it when `add` is set. 0 with the last error set when it failed. */
static DWORD run_count(const char *path, int add) {
    st.last_error = EVERYTHING_ERROR_INVALIDPARAMETER;
    if (!path || *path != '/') return 0;
    st.last_error = EVERYTHING_ERROR_IPC;
    int fd = connect_service();
    if (fd < 0) return 0;
    uint32_t row = 0;
    uint64_t count = 0;
    int found = find_file(fd, path, &row), ok = found >= 0;
    if (found == 1 && add) {
        uint8_t ran[13] = {6}; /* Request::Ran, one range */
        put32(ran + 1, 1);
        put32(ran + 5, row);
        put32(ran + 9, row);
        size_t n = 0;
        uint8_t *body = exchange(fd, ran, sizeof ran, &n);
        ok = body && body[0] == 4;
        free(body);
    }
    if (found == 1 && ok) ok = ask_numbers(fd, RUN_COUNT, row, 1, &count) == 1;
    close(fd);
    /* Not in the index: it has no count to read, and one opening is still noted by its path (as `es` does). */
    if (!found && add) return set_run_count(path, 1) ? 1 : 0;
    if (ok) st.last_error = EVERYTHING_OK;
    return ok ? (DWORD)count : 0;
}

DWORD Everything_GetRunCountFromFileNameA(LPCSTR path) { return run_count(path, 0); }
DWORD Everything_IncRunCountFromFileNameA(LPCSTR path) { return run_count(path, 1); }
BOOL Everything_SetRunCountFromFileNameA(LPCSTR path, DWORD count) {
    if (!path || *path != '/') {
        st.last_error = EVERYTHING_ERROR_INVALIDPARAMETER;
        return FALSE;
    }
    return set_run_count(path, count);
}
DWORD Everything_GetRunCountFromFileNameW(LPCWSTR path) {
    char *s = path ? wide_to_utf8(path) : NULL;
    DWORD count = Everything_GetRunCountFromFileNameA(s);
    free(s);
    return count;
}
DWORD Everything_IncRunCountFromFileNameW(LPCWSTR path) {
    char *s = path ? wide_to_utf8(path) : NULL;
    DWORD count = Everything_IncRunCountFromFileNameA(s);
    free(s);
    return count;
}
BOOL Everything_SetRunCountFromFileNameW(LPCWSTR path, DWORD count) {
    char *s = path ? wide_to_utf8(path) : NULL;
    BOOL ok = Everything_SetRunCountFromFileNameA(s, count);
    free(s);
    return ok;
}
/* No path and no count: all of the caller's history. */
BOOL Everything_DeleteRunHistory(void) { return set_run_count("", 0); }
/* The service writes the history by itself every few minutes and when it stops; this says whether it is there to. */
BOOL Everything_SaveRunHistory(void) {
    uint8_t status = 2; /* Request::Status */
    return request(&status, 1, 2);
}

/* Whether the caller's window is running: it listens on a socket in the account's own runtime folder. */
static int window_running(void) {
    const char *dir = secure_getenv("XDG_RUNTIME_DIR");
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    int n = dir && *dir ? snprintf(addr.sun_path, sizeof addr.sun_path, "%s/everywhere-gui-%u", dir, getuid())
                        : snprintf(addr.sun_path, sizeof addr.sun_path, "/run/user/%u/everywhere-gui-%u", getuid(), getuid());
    int fd = n > 0 && (size_t)n < sizeof addr.sun_path ? socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0) : -1;
    if (fd < 0) return 0;
    int listening = connect(fd, (struct sockaddr *)&addr, sizeof addr) == 0;
    close(fd);
    return listening;
}

/* Asks the window to exit, through its own command line as `es -exit` does. The service is the machine's and stays. */
BOOL Everything_Exit(void) {
    st.last_error = EVERYTHING_ERROR_IPC;
    if (!window_running()) return FALSE;
    /* A program with more rights than its caller must not start a window in the caller's environment. */
    st.last_error = EVERYTHING_ERROR_INVALIDCALL;
    if (getauxval(AT_SECURE)) return FALSE;
    char *const args[] = {"everywhere", "-no-first-instance", "-exit", "-wait", NULL};
    pid_t pid;
    if (posix_spawn(&pid, "/usr/local/bin/everywhere", NULL, NULL, args, environ) &&
        posix_spawn(&pid, "/usr/bin/everywhere", NULL, NULL, args, environ))
        return FALSE;
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    if (window_running()) return FALSE;
    st.last_error = EVERYTHING_OK;
    return TRUE;
}

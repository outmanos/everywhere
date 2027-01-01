// The window test, split by area: windowTest() (windowtest.cpp) makes the window and the context; each section is one
// area of checks, in the order they run. Not for other code.
#pragma once

#include <QDir>
#include <QString>
#include <functional>

// Where a check makes files the index must see: EVERYWHERE_TEST_FOLDER when set, else the temporary folder on Windows
// and the home folder elsewhere (the Linux service does not index /tmp, a tmpfs).
inline QString indexedTestFolder() {
#ifdef Q_OS_WIN
    const QString fallback = QDir::tempPath();
#else
    const QString fallback = QDir::homePath();
#endif
    return QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", fallback));
}

class MainWindow;
class QTableView;
class QTemporaryDir;
class ResultModel;

// What every section shares: the window under test, how a check is counted, and how to wait for a search.
struct WindowTestContext {
    const QString &socket;
    QTemporaryDir &settingsDir;
    int &failures;
    std::function<void(bool, const char *)> check;
    MainWindow &window;
    QString &error;
    std::function<void(const std::function<void()> &)> settle;
    QTableView *view;
    ResultModel *model;
    int total;
};

void section01(WindowTestContext &ctx);
void section02(WindowTestContext &ctx);
void section03(WindowTestContext &ctx);
void section04(WindowTestContext &ctx);
void section05(WindowTestContext &ctx);
void section06(WindowTestContext &ctx);
void section07(WindowTestContext &ctx);
void section08(WindowTestContext &ctx);
void section09(WindowTestContext &ctx);
void section10(WindowTestContext &ctx);
void section11(WindowTestContext &ctx);
void section12(WindowTestContext &ctx);
void section13(WindowTestContext &ctx);
void section14(WindowTestContext &ctx);
void section15(WindowTestContext &ctx);
void section16(WindowTestContext &ctx);
void section17(WindowTestContext &ctx);
void section18(WindowTestContext &ctx);
void section19(WindowTestContext &ctx);
void section21(WindowTestContext &ctx);
void section22(WindowTestContext &ctx);
void section23(WindowTestContext &ctx);
void section26(WindowTestContext &ctx);
void section27(WindowTestContext &ctx);
void section28(WindowTestContext &ctx);
void section29(WindowTestContext &ctx);
void section30(WindowTestContext &ctx);
void section31(WindowTestContext &ctx);
void section32(WindowTestContext &ctx);
void section33(WindowTestContext &ctx);
void section34(WindowTestContext &ctx);
void section35(WindowTestContext &ctx);
void section36(WindowTestContext &ctx);
void section37(WindowTestContext &ctx);
void section38(WindowTestContext &ctx);
void section39(WindowTestContext &ctx);
void section40(WindowTestContext &ctx);
void section41(WindowTestContext &ctx);
void section42(WindowTestContext &ctx);
void section43(WindowTestContext &ctx);
void section44(WindowTestContext &ctx);
void section45(WindowTestContext &ctx);
void section46(WindowTestContext &ctx);
void section47(WindowTestContext &ctx);
void section48(WindowTestContext &ctx);
void section49(WindowTestContext &ctx);
void section50(WindowTestContext &ctx);
void section51(WindowTestContext &ctx);
void section52(WindowTestContext &ctx);
void section53(WindowTestContext &ctx);
void section54(WindowTestContext &ctx);
void section55(WindowTestContext &ctx);
void section56(WindowTestContext &ctx);
void section57(WindowTestContext &ctx);
void section58(WindowTestContext &ctx);
void section59(WindowTestContext &ctx);
void section60(WindowTestContext &ctx);
void section61(WindowTestContext &ctx);
void section62(WindowTestContext &ctx);
void section63(WindowTestContext &ctx);
void section64(WindowTestContext &ctx);
void section65(WindowTestContext &ctx);
void section66(WindowTestContext &ctx);
void section67(WindowTestContext &ctx);
void section68(WindowTestContext &ctx);
void section69(WindowTestContext &ctx);
void section70(WindowTestContext &ctx);
void section71(WindowTestContext &ctx);
void section72(WindowTestContext &ctx);
void section73(WindowTestContext &ctx);
void section74(WindowTestContext &ctx);
void section75(WindowTestContext &ctx);
void section76(WindowTestContext &ctx);
void section77(WindowTestContext &ctx);
void section78(WindowTestContext &ctx);
void section79(WindowTestContext &ctx);
void section80(WindowTestContext &ctx);
void section81(WindowTestContext &ctx);
void section82(WindowTestContext &ctx);
void section83(WindowTestContext &ctx);
void section84(WindowTestContext &ctx);
void section85(WindowTestContext &ctx);
void section86(WindowTestContext &ctx);
void section87(WindowTestContext &ctx);
void section88(WindowTestContext &ctx);
void section89(WindowTestContext &ctx);
void section90(WindowTestContext &ctx);
void section91(WindowTestContext &ctx);
void section92(WindowTestContext &ctx);
void section93(WindowTestContext &ctx);
void section94(WindowTestContext &ctx);
void section95(WindowTestContext &ctx);

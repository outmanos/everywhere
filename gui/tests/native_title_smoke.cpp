#include "nativetitleapi.h"
#include <QApplication>
#include <QHBoxLayout>
#include <QLibrary>
#include <QTest>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QLibrary library(QCoreApplication::applicationDirPath() + QStringLiteral("/../gui/native-decoration/libeverywhere-native-title.so"));
    const auto entry = reinterpret_cast<NativeTitleEntry>(library.resolve("everywhere_native_title_api"));
    if (!entry || entry()->version != 2) { std::fprintf(stderr, "%s\n", qPrintable(library.errorString())); return 1; }
    QWidget window; window.setWindowTitle(QStringLiteral("Native decoration test")); window.resize(500, 80); window.show(); QTest::qWait(20);
    int menus = 0;
    QObject *session = entry()->create(&window, &window, [](void *context, const QPoint &) { ++*static_cast<int *>(context); }, &menus);
    if (!session || session->property("nativeDecorationTheme").toString().isEmpty()) return 1;
    auto *layout = new QHBoxLayout(&window);
    QAbstractButton *menu = nullptr, *maximize = nullptr;
    for (int kind : {0, 1, 2, 4}) {
        auto *button = entry()->button(session, kind, &window);
        if (!button || !button->property("nativeDecorationControl").toBool()) return 1;
        button->setFixedSize(button->sizeHint()); layout->addWidget(button, 0, Qt::AlignLeft);
        if (kind == 0) menu = button;
        if (kind == 2) maximize = button;
    }
    QTest::qWait(20);
    for (auto *button : window.findChildren<QAbstractButton *>()) {
        if (button == menu) continue;
        const QImage pixels = button->grab().toImage();
        const QColor background = pixels.pixelColor(0, 0);
        int ink = 0;
        for (int y = 0; y < pixels.height(); ++y) for (int x = 0; x < pixels.width(); ++x) if (pixels.pixelColor(x, y) != background) ++ink;
        if (!ink) { std::fprintf(stderr, "native title control did not paint\n"); return 1; }
    }
    QTest::mouseClick(maximize, Qt::LeftButton); QTest::qWait(30);
    if (!window.isMaximized()) return 1;
    QTest::mouseClick(maximize, Qt::LeftButton); QTest::qWait(30);
    if (window.isMaximized()) return 1;
    QTest::mouseClick(menu, Qt::RightButton); QTest::qWait(30);
    if (menus != 1) return 1;
    QTest::mouseClick(menu, Qt::LeftButton); QTest::qWait(30);
    if (menus != 2) return 1;
    std::printf("ok: %s supplies real decoration buttons, native maximize/restore requests and right-click icon menu requests\n", qPrintable(session->property("nativeDecorationTheme").toString()));
}

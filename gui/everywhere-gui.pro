QT += widgets network
# A release build names its version in the environment (the package workflow does); other builds are "development".
EVERYWHERE_VERSION = $$(EVERYWHERE_VERSION)
!isEmpty(EVERYWHERE_VERSION): DEFINES += EVERYWHERE_VERSION=\\\"$$EVERYWHERE_VERSION\\\"
# The desktop's own window menu on Wayland (the icon of the title bar), where Qt's Wayland client has its private headers.
linux:qtHaveModule(waylandclient):versionAtLeast(QT_VERSION, 6.12.0) {
    QT += waylandclient-private gui-private
    DEFINES += EVERYWHERE_WAYLAND_MENU
}
CONFIG += c++20 release warn_on
TARGET = everywhere
INCLUDEPATH += src
QMAKE_CXXFLAGS += -Wall -Wextra -Wno-unused-parameter
# Build profiles, chosen with `qmake EVERYWHERE_PROFILE=<name>` (rc when none is given, which is what CI uses):
#   dev      lightly optimized, no tests: the quick build for working on the program
#   release  fully optimized, no tests: what is shipped
#   rc       fully optimized, with --selftest and --windowtest (src/tests): for a release candidate and CI
isEmpty(EVERYWHERE_PROFILE): EVERYWHERE_PROFILE = rc
equals(EVERYWHERE_PROFILE, dev) {
    QMAKE_CXXFLAGS_RELEASE -= -O2
    QMAKE_CXXFLAGS_RELEASE += -Og
} else:equals(EVERYWHERE_PROFILE, release) {
} else:equals(EVERYWHERE_PROFILE, rc) {
    DEFINES += EVERYWHERE_WITH_TESTS
    HEADERS += src/tests/tests.h
    SOURCES += src/tests/windowtest.cpp src/tests/windowtest_part1.cpp src/tests/windowtest_part2.cpp src/tests/windowtest_part3.cpp src/tests/windowtest_part4.cpp src/tests/windowtest_part5.cpp src/tests/windowtest_part6.cpp src/tests/windowtest_part7.cpp src/tests/windowtest_part8.cpp src/tests/selftest.cpp src/tests/viewtermstest.cpp src/tests/randomtest.cpp src/tests/rubbishtest.cpp
    HEADERS += src/tests/windowtest_p.h
    RESOURCES += src/tests/tests.qrc
} else {
    error("EVERYWHERE_PROFILE must be dev, release or rc, not $$EVERYWHERE_PROFILE")
}

HEADERS += src/viewterms.h src/settingsfile.h src/selfinstall.h
SOURCES += src/selfinstall.cpp src/viewterms.cpp src/mainwindow_viewterms.cpp

RESOURCES += everywhere.qrc
# Answers KRunner and GNOME's search over D-Bus.
linux {
    QT += dbus
    HEADERS += src/desktopsearch.h
    SOURCES += src/desktopsearch.cpp
}
win32: RC_ICONS = $$PWD/resources/everywhere.ico
# The Windows file clipboard needs the OLE and shell interfaces; the source is empty elsewhere.
win32: LIBS += -luuid -lole32 -lshell32 -lpropsys
win32: HEADERS += src/pluginhost.h src/pluginhostapi.h
win32: SOURCES += src/pluginhost.cpp src/pluginhostapi.cpp
win32: LIBS += -lwinspool -lws2_32 -lcomctl32 -lcomdlg32 -lgdi32 -luxtheme
HEADERS += src/listselection.h src/gridview.h src/protocol.h src/serviceworker.h src/resultmodel.h src/mainwindow.h src/appsettings.h src/optionsdialog.h src/previewpane.h src/bookmarksdialog.h src/commandline.h src/hotkey.h src/behavior.h src/marks.h src/thumbnails.h src/omissionsdialog.h src/look.h src/resultcolors.h src/importer.h src/importdialog.h src/bookmarkeditor.h src/filtereditor.h src/choices.h src/historydialog.h src/editdialogs.h src/advancedsearch.h src/toolsdialogs.h src/filtersdialog.h src/indexpages.h src/indexswitches.h src/windowsclipboard.h src/shellintegration.h src/serverpages.h src/updatecheck.h src/windowsproperties.h src/fileicons.h
SOURCES += src/protocol.cpp src/serviceworker.cpp src/resultmodel.cpp src/mainwindow.cpp src/main.cpp src/appsettings.cpp src/optionsdialog.cpp src/previewpane.cpp src/bookmarksdialog.cpp src/commandline.cpp src/hotkey.cpp src/behavior.cpp src/marks.cpp src/thumbnails.cpp src/omissionsdialog.cpp src/look.cpp src/resultcolors.cpp src/importer.cpp src/importdialog.cpp src/bookmarkeditor.cpp src/filtereditor.cpp src/choices.cpp src/historydialog.cpp src/editdialogs.cpp src/advancedsearch.cpp src/toolsdialogs.cpp src/filtersdialog.cpp src/indexpages.cpp src/indexswitches.cpp src/windowsclipboard.cpp src/shellintegration.cpp src/serverpages.cpp src/updatecheck.cpp src/windowsproperties.cpp src/fileicons.cpp

HEADERS += src/resultsexport.h src/files.h src/longaction.h src/sessionend.h src/slowreads.h
SOURCES += src/resultsexport.cpp src/files.cpp src/filecopy.cpp src/sessionend.cpp src/slowreads.cpp

SOURCES += src/filelisteditor.cpp src/inlinerename.cpp src/sidebar.cpp

HEADERS += src/menuhints.h src/mainwindow_p.h src/renamefield.h src/sidebar.h
SOURCES += src/menuhints.cpp

DISTFILES += src/propertyfacts.inc src/propertycatalog.inc src/everything3props.inc

HEADERS += src/resultsaccessible.h src/tooltips.h src/spoken.h src/plaintext.h src/drawing.h
SOURCES += src/resultsaccessible.cpp src/tooltips.cpp src/plaintext.cpp src/drawing.cpp
SOURCES += src/linuxindexpages.cpp
DISTFILES += src/optiontips.inc src/indextips.inc

SOURCES += src/advancedsearchparse.cpp

HEADERS += src/searchlists.h
SOURCES += src/searchlists.cpp

HEADERS += src/etpclient.h
SOURCES += src/etpclient.cpp

SOURCES += src/menustatus.cpp src/titlebar.cpp src/splitview.cpp src/mainwindowpanes.cpp src/mainwindow_actions.cpp src/mainwindow_commands.cpp src/mainwindow_dialogs.cpp src/mainwindow_results.cpp src/winstyle.cpp src/appicon.cpp
HEADERS += src/menustatus.h src/titlebar.h src/splitview.h src/winstyle.h src/appicon.h src/glyphs.h
DISTFILES += src/menuhints.inc

# Reuse KDE's installed decoration renderer when its SDK is available. Other desktops/builds stay independent.
linux:exists(/usr/include/KDecoration3/kdecoration3/private/decorationbridge.h):exists(/usr/include/KF6/KCoreAddons/KPluginFactory):exists(/usr/include/KF6/KColorScheme/KColorScheme) {
    native_decoration.target = $$OUT_PWD/native-decoration/libeverywhere-native-title.so
    native_decoration.depends = $$PWD/src/nativetitlekde.cpp $$PWD/src/nativetitleapi.h $$PWD/native-decoration.pro
    native_decoration.commands = mkdir -p $$shell_quote($$OUT_PWD/native-decoration) && cd $$shell_quote($$OUT_PWD/native-decoration) && $$QMAKE_QMAKE $$shell_quote($$PWD/native-decoration.pro) && $(MAKE)
    QMAKE_EXTRA_TARGETS += native_decoration
    PRE_TARGETDEPS += $$native_decoration.target
}
DISTFILES += native-decoration.pro src/nativetitleapi.h src/nativetitlekde.cpp

HEADERS += src/i18n.h

HEADERS += src/windowsstandalone.h
SOURCES += src/windowsstandalone.cpp

win32:LIBS += -ladvapi32 -lshell32 -luser32 -lshlwapi
win32:HEADERS += src/everythingipc.h src/shellmenu.h src/windowshotkeys.h
win32:SOURCES += src/everythingipc.cpp src/shellmenu.cpp src/windowshotkeys.cpp
win32:HEADERS += src/stallrecord.h
win32:SOURCES += src/stallrecord.cpp
win32:LIBS += -ldbghelp

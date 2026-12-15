TARGET = harbour-felisradioinfo

QT += core qml quick dbus network
CONFIG += sailfishapp_no_deploy_qml sailfishapp c++11

SOURCES += src/main.cpp src/networkinfo.cpp
HEADERS += src/networkinfo.h src/version.h
!isEmpty(RADIOINFO_BUILD_VERSION): DEFINES += RADIOINFO_BUILD_VERSION=$$RADIOINFO_BUILD_VERSION

qml_root.files = qml/harbour-felisradioinfo.qml
qml_root.path = /usr/share/$${TARGET}/qml
qml_pages.files = qml/pages/MainPage.qml qml/pages/AboutPage.qml qml/pages/PlainDetailItem.qml
qml_pages.path = /usr/share/$${TARGET}/qml/pages
qml_cover.files = qml/cover/CoverPage.qml
qml_cover.path = /usr/share/$${TARGET}/qml/cover
qml_icon.files = icons/172x172/harbour-felisradioinfo.png
qml_icon.path = /usr/share/$${TARGET}/qml
INSTALLS += qml_root qml_pages qml_cover qml_icon
SAILFISHAPP_ICONS = 86x86 108x108 128x128 172x172

TRANSLATIONS += translations/harbour-felisradioinfo-cs.ts
DISTFILES += sailjail/FelisRadioInfoDiagnostics.permission harbour-felisradioinfo.desktop rpm/harbour-felisradioinfo.spec README.md LICENSE CHANGELOG.md translations/harbour-felisradioinfo-en.ts

# Preserve SDK flags; add explicit hardening for the native executable.
QMAKE_CXXFLAGS -= -fstack-protector
QMAKE_CXXFLAGS_RELEASE -= -fstack-protector
QMAKE_CXXFLAGS += -fPIC
QMAKE_CXXFLAGS_RELEASE += -fstack-protector-strong
QMAKE_CXXFLAGS_DEBUG += -fstack-protector-strong
QMAKE_LFLAGS += -pie -Wl,-z,relro,-z,now,-z,noexecstack

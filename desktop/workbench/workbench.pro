QT = core network widgets dbus
CONFIG += c++17 release link_pkgconfig
CONFIG -= app_bundle
TARGET = farloom-service
DEFINES += STUDIO_WORKBENCH_GUARDED_VIEWER
SOURCES = main.cpp nativehost.cpp updater.cpp account.cpp ../studio/studiomodel.cpp ../studio/studiosession.cpp ../studio/sessionnative.cpp \
          ../console/model.cpp ../console/controller.cpp ../console/process.cpp ../console/discovery.cpp \
          ../console/hostmanager.cpp ../console/hostapi.cpp ../console/avahi.cpp
HEADERS = updater.h account.h ../studio/studiomodel.h ../studio/studiosession.h ../studio/sessionnative.h \
          ../console/model.h ../console/controller.h ../console/process.h ../console/discovery.h nativehost.h \
          ../console/hostmanager.h ../console/hostapi.h ../console/avahi.h
LIBS += -lcrypto
INCLUDEPATH += $$OUT_PWD
PKGCONFIG += gtk+-3.0
QMAKE_CXXFLAGS += -Wall -Wextra -Werror -fstack-protector-strong
QMAKE_LFLAGS += -Wl,-z,relro,-z,now

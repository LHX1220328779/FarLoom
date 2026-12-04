QT = core network dbus testlib
CONFIG += c++17 console release testcase
CONFIG -= app_bundle
TARGET = avahi-tests
SOURCES = avahi-tests.cpp avahi.cpp
HEADERS = avahi.h
QMAKE_CXXFLAGS += -Wall -Wextra -Werror -fstack-protector-strong
QMAKE_LFLAGS += -Wl,-z,relro,-z,now

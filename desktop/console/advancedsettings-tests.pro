QT = core gui widgets network testlib
CONFIG += c++17 console release testcase
CONFIG -= app_bundle
TARGET = advancedsettings-tests
SOURCES = advancedsettings-tests.cpp advancedsettings.cpp model.cpp
HEADERS = advancedsettings.h model.h
QMAKE_CXXFLAGS += -Wall -Wextra -Werror -fstack-protector-strong
QMAKE_LFLAGS += -Wl,-z,relro,-z,now

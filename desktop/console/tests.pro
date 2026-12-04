QT = core gui network testlib
CONFIG += c++17 console release testcase
CONFIG -= app_bundle
TARGET = console-tests
SOURCES = tests.cpp model.cpp controller.cpp process.cpp
HEADERS = model.h controller.h process.h
QMAKE_CXXFLAGS += -Wall -Wextra -Werror -fstack-protector-strong
QMAKE_LFLAGS += -Wl,-z,relro,-z,now

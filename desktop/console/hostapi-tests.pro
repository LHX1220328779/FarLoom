QT = core gui network testlib
CONFIG += c++17 console release testcase
CONFIG -= app_bundle
TARGET = hostapi-tests
SOURCES = hostapi-tests.cpp hostapi.cpp model.cpp
HEADERS = hostapi.h model.h
QMAKE_CXXFLAGS += -Wall -Wextra -Werror -fstack-protector-strong
QMAKE_LFLAGS += -Wl,-z,relro,-z,now

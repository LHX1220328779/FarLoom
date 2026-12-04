QT = core network testlib
CONFIG += c++17 console release testcase
CONFIG -= app_bundle
TARGET = discovery-tests
SOURCES = discovery-tests.cpp discovery.cpp
HEADERS = discovery.h
QMAKE_CXXFLAGS += -Wall -Wextra -Werror -fstack-protector-strong
QMAKE_LFLAGS += -Wl,-z,relro,-z,now

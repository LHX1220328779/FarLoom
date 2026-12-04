QT = core network testlib
CONFIG += c++17 console release testcase
CONFIG -= app_bundle
TARGET = studiomodel-tests
SOURCES = studiomodel-tests.cpp studiomodel.cpp ../console/model.cpp
HEADERS = studiomodel.h ../console/model.h
QMAKE_CXXFLAGS += -Wall -Wextra -Werror

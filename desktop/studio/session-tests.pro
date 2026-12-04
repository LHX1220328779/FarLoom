QT = core network testlib
CONFIG += c++17 console release testcase
CONFIG -= app_bundle
TARGET = studio-session-tests
DEFINES += STUDIO_SESSION_FIXTURE
SOURCES = session-tests.cpp studiomodel.cpp studiosession.cpp sessionnative.cpp ../console/model.cpp ../console/controller.cpp ../console/process.cpp
HEADERS = studiomodel.h studiosession.h sessionnative.h ../console/model.h ../console/controller.h ../console/process.h
QMAKE_CXXFLAGS += -Wall -Wextra -Werror

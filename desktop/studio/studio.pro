QT = core gui qml quick quickcontrols2 network
CONFIG += c++17 release
CONFIG -= app_bundle
TARGET = farloom-studio
SOURCES = main.cpp studiomodel.cpp studiosession.cpp sessionnative.cpp ../console/model.cpp ../console/controller.cpp ../console/process.cpp
HEADERS = studiomodel.h studiosession.h sessionnative.h ../console/model.h ../console/controller.h ../console/process.h
RESOURCES = studio.qrc
QMAKE_CXXFLAGS += -Wall -Wextra -Werror -fstack-protector-strong
QMAKE_LFLAGS += -Wl,-z,relro,-z,now
contains(CONFIG, studio_review) {
    TARGET = studio-review
    QT += testlib
    DEFINES += STUDIO_REVIEW
    SOURCES += review.cpp
}

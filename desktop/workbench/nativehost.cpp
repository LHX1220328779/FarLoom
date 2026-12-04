#include "nativehost.h"
#include "../studio/sessionnative.h"
#include <QDir>
#include <QStandardPaths>

WorkbenchHost::WorkbenchHost()
    : manager(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/farloom/host",
              StudioNative::consoleRuntime()) {
    poll.setInterval(1500);
    connect(&poll, &QTimer::timeout, &manager, &FarLoom::HostManager::refreshPairings);
    connect(&manager, &FarLoom::HostManager::changed, this, &WorkbenchHost::changed);
    connect(&manager, &FarLoom::HostManager::pairings, this, [this](const QJsonArray &rows) {
        if (page != "pair" || approving || requests == rows) return;
        requests = rows; emit changed();
    });
    connect(&manager, &FarLoom::HostManager::clients, this, [this](const QJsonArray &rows) {
        if (page == "clients") { clients = rows; emit changed(); }
    });
    connect(&manager, &FarLoom::HostManager::notice, this, [this](const QString &message, bool failed) {
        detail = message; error = failed;
        if (approving) {
            approving = false;
            if (!failed) leavePage();
            else if (page == "pair") poll.start();
        }
        emit changed();
    });
    connect(&manager, &FarLoom::HostManager::stopped, this, [this] {
        leavePage();
        if (!error) detail.clear();
        emit changed();
        if (exiting) emit safeToQuit();
    });
}

void WorkbenchHost::leavePage() {
    poll.stop(); page.clear(); requests = {}; clients = {};
}

QJsonObject WorkbenchHost::state() const {
    QJsonArray devices;
    for (const auto &item : clients) {
        auto row = item.toObject();
        row["canChange"] = row["distinct_name"] == true && row["enabled"].isBool() && row["access_leaf"].toString().size() == 64;
        row.remove("access_leaf"); row.remove("source_name"); row.remove("distinct_name"); devices.append(row);
    }
    return {{"available",true},{"busy",manager.busy()},{"active",active()},{"ready",manager.ready()},
            {"address",manager.ready() ? manager.address() : QString()},{"network",manager.network()},
            {"page",page},{"detail",detail},{"error",error},{"requests",requests},{"clients",devices},
            {"approving",approving},{"confirmExit",confirmExit}};
}

void WorkbenchHost::requestExit() {
    if (!active()) { emit safeToQuit(); return; }
    confirmExit = true; emit changed();
}

bool WorkbenchHost::dispatch(const QString &action, const QJsonObject &packet) {
    if (action == "host.exit" && confirmExit && packet["value"].isBool()) {
        confirmExit = false; exiting = packet["value"].toBool();
        if (exiting) { leavePage(); if (active()) manager.stop(); else emit safeToQuit(); }
        emit changed(); return true;
    }
    if (action == "host.back") { leavePage(); emit changed(); return true; }
    if (action == "host.start" && !active()) {
        const auto network = packet["network"].toString();
        if (network != "" && network != "lan" && network != "tailnet") return false;
        error = false; manager.start(network); return true;
    }
    if (action == "host.stop" && active()) { leavePage(); manager.stop(); return true; }
    if (!manager.ready() || approving) return false;
    if (action == "host.pair") {
        leavePage(); page = "pair"; error = false; poll.start(); manager.refreshPairings(); emit changed(); return true;
    }
    if (action == "host.clients" && !manager.busy()) {
        leavePage(); page = "clients"; error = false; manager.refreshClients(); emit changed(); return true;
    }
    if (manager.busy()) return false;
    const auto id = packet["target"].toString();
    if (action == "host.approve" && page == "pair") {
        for (const auto &entry : requests) {
            const auto row = entry.toObject();
            if (row["id"] != id || row["ambiguous_name"] != false) continue;
            poll.stop(); approving = true; error = false;
            manager.approve(id, packet["pin"].toString(), packet["alias"].toString()); return true;
        }
    }
    if (page == "clients" && (action == "host.access" || action == "host.revoke")) {
        for (const auto &entry : clients) {
            const auto row = entry.toObject();
            if (row["uuid"] != id) continue;
            if (action == "host.revoke") { manager.revoke(id); return true; }
            if (!row["enabled"].isBool() || row["enabled"] != packet["expected"] ||
                row["distinct_name"] != true || row["access_leaf"].toString().size() != 64) return false;
            manager.setClientAccess(id, row["source_name"].toString(), row["enabled"].toBool(), row["access_leaf"].toString());
            return true;
        }
    }
    return false;
}

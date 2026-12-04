#include "studiomodel.h"
#include <QAccessible>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickView>
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QTest>
#include <QWheelEvent>
#include <stdexcept>
#include <functional>

bool saveDemoView(QQuickView &view, const QString &directory, const QString &name);

namespace {
void require(bool value, const QString &message) {
    if (!value) throw std::runtime_error(message.toStdString());
}

QQuickItem *findItem(QQuickItem *node, const QString &name, bool visible = true) {
    if (!node || (visible && !node->isVisible())) return nullptr;
    if (node->objectName() == name) return node;
    for (auto *child : node->childItems())
        if (auto *found = findItem(child, name, visible)) return found;
    return nullptr;
}

QQuickItem *item(QQuickView &view, const QString &name) {
    auto *found = findItem(view.contentItem(), name);
    require(found && found->isEnabled(), "Missing visible enabled item: " + name);
    return found;
}

QPoint centerOf(QQuickView &view, QQuickItem *control) {
    const QString name = control->objectName();
    const QPointF center = control->mapToScene(control->boundingRect().center());
    require(QRectF(QPointF(), view.size()).contains(center), "Outside window: " + name);
    for (auto *parent = control->parentItem(); parent; parent = parent->parentItem())
        require(!parent->clip() || parent->contains(parent->mapFromScene(center)), "Clipped hit target: " + name);
    return center.toPoint();
}

void click(QQuickView &view, const QString &name) {
    auto *control = item(view, name);
    auto *accessible = QAccessible::queryAccessibleInterface(control);
    require(accessible && !accessible->text(QAccessible::Name).trimmed().isEmpty(), "Missing accessible name: " + name);
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, centerOf(view, control));
    QTest::qWait(240);
}

QJsonObject observeAction(QQuickView &view, const QString &name, const std::function<bool()> &changed) {
    auto *control = item(view, name);
    const auto point = centerOf(view, control);
    require(!changed() && !control->property("down").toBool(), "Invalid initial state: " + name);
    QElapsedTimer elapsed;
    elapsed.start();
    QTest::mousePress(&view, Qt::LeftButton, Qt::NoModifier, point, 0);
    require(control->property("down").toBool() && !changed(), "No press feedback or premature action: " + name);
    const auto pressed = elapsed.nsecsElapsed();
    elapsed.restart();
    QTest::mouseRelease(&view, Qt::LeftButton, Qt::NoModifier, point, 0);
    require(QTest::qWaitFor(changed, 1500), "No observable change after release: " + name);
    return {{"control", name}, {"press_to_down_us", pressed / 1000}, {"release_to_ui_state_us", elapsed.nsecsElapsed() / 1000}};
}

void scrollToControl(QQuickView &view, const QString &name) {
    auto *control = item(view, name);
    auto *scroll = item(view, "workspaceScroll");
    for (int step = 0; step < 30; ++step) {
        require(QTest::qWaitFor([&] { return !scroll->property("moving").toBool(); }, 1500), "Wheel did not settle");
        const auto position = control->mapToItem(scroll, control->boundingRect().center());
        if (scroll->contains(position)) { centerOf(view, control); return; }
        const auto point = scroll->mapToScene(scroll->boundingRect().center());
        QWheelEvent event(point, view.mapToGlobal(point.toPoint()), QPoint(), QPoint(0, position.y() < 0 ? 120 : -120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&view, &event);
        QTest::qWait(120);
    }
    require(false, "Wheel could not reveal " + name);
}

void keyboardActivate(QQuickView &view, const QString &name) {
    auto *target = item(view, name);
    for (int step = 0; step < 48 && view.activeFocusItem() != target; ++step) {
        QTest::keyClick(&view, Qt::Key_Tab);
        QTest::qWait(5);
    }
    require(view.activeFocusItem() == target, "Unreachable by Tab: " + name);
    centerOf(view, target);
    QTest::keyClick(&view, Qt::Key_Space);
    QTest::qWait(240);
}

int idleSwaps(QQuickView &view) {
    int swaps = 0;
    const auto connection = QObject::connect(&view, &QQuickWindow::frameSwapped, &view, [&] { ++swaps; });
    QTest::qWait(400);
    QObject::disconnect(connection);
    return swaps;
}
}

bool writeLibraryFixture(const QString &path) {
    QJsonArray devices;
    for (int index = 0; index < 13; ++index) {
        auto settings = FarLoom::Settings::profile("balanced").record;
        settings["fps"] = index == 12 ? 90 : 60;
        devices.append(QJsonObject{{"address", QString("studio-%1.local").arg(index + 1)},
                                   {"name", QString("样机 %1").arg(index + 1)}, {"settings", settings}});
    }
    const auto data = QJsonDocument(QJsonObject{{"version", 1}, {"devices", devices}}).toJson();
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size();
}

bool checkHandoff(QQuickView &view, StudioModel &model) {
    try {
        require(!model.demo() && model.devices().isEmpty(), "Handoff requires an empty local fixture");
        QAccessible::setActive(true);
        click(view, "appearanceNav");
        scrollToControl(view, "openConsoleAction");
        auto *button = item(view, "openConsoleAction");
        QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, centerOf(view, button));
        return true;
    } catch (const std::exception &error) {
        qCritical("Handoff fixture: %s", error.what());
        return false;
    }
}

int reviewDemo(QQuickView &view, StudioModel &model, QObject &prefs, const QString &directory, bool empty, bool large, bool library) {
    QJsonArray shots;
    auto capture = [&](const QString &name) {
        QSignalSpy presented(&view, &QQuickWindow::frameSwapped);
        view.update();
        require(QTest::qWaitFor([&] { return !presented.isEmpty(); }, 1500), "No rendered frame for " + name);
        require(saveDemoView(view, directory, name), "Could not save " + name);
        shots.append(QJsonObject{{"name", name}, {"width", view.width()}, {"height", view.height()}});
    };
    auto finish = [&](const QString &name, QJsonObject record) {
        record.insert("qt", qVersion());
        record.insert("software_offscreen", true);
        record.insert("screenshots", shots);
        QFile output(QDir(directory).filePath(name + ".json"));
        const auto data = QJsonDocument(record).toJson();
        require(output.open(QIODevice::WriteOnly | QIODevice::NewOnly) && output.write(data) == data.size(), "Incomplete UI receipt: " + name);
        return 0;
    };
    try {
        require(view.rootObject()->objectName() == "studioRoot", "Expected studio scene");
        require(prefs.property("darkMode").toBool(), "Fresh isolated workspace must use graphite");
        require(view.rendererInterface()->graphicsApi() == QSGRendererInterface::Software && QImageReader::supportedImageFormats().contains("svg"),
                "Software scene graph and SVG decoder are required");
        QAccessible::setActive(true);
        view.requestActivate();
        QTest::qWait(50);
        if (empty) {
            require(model.devices().isEmpty() && model.selectedIndex() == -1, "Temporary device library is not empty");
            require(!findItem(view.contentItem(), "deviceArt", false), "Empty library decoded decorative art");
            capture("first-launch");
            auto *source = item(view, "heroAction");
            const auto opened = observeAction(view, "heroAction", [&] { return findItem(view.contentItem(), "sessionPairName") != nullptr; });
            require(QTest::qWaitFor([&] { return view.activeFocusItem() == item(view, "sessionPairName"); }, 500),
                    "Pairing did not focus the device name field");
            QPointer<QQuickItem> field = item(view, "sessionPairAddress");
            require(!findItem(view.contentItem(), "sessionPairStart")->isEnabled(), "Empty fields enabled pairing");
            QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, centerOf(view, field));
            QTest::keyClick(&view, Qt::Key_A);
            require(field->property("text").toString() == "a", "Pair field did not accept keyboard input");
            capture("pair-draft");
            QTest::keyClick(&view, Qt::Key_Escape);
            require(QTest::qWaitFor([&] { return field.isNull(); }, 1500) && view.activeFocusItem() == source
                    && model.devices().isEmpty(), "Dismissed pairing retained form, focus or wrote a device");
            click(view, "devicesNav");
            click(view, "refreshAction");
            require(!model.editing() && !findItem(view.contentItem(), "deviceRow0"), "Empty library fabricated a device");
            capture("empty-library");
            return finish("empty-library", {{"fixture_devices", 0}, {"pair_form_cancelled_without_save", true},
                          {"empty_art_not_created", true}, {"local_action", opened}});
        }
        if (library) {
            auto created = [&](int index) { return findItem(view.contentItem(), QString("deviceRow%1").arg(index), false) != nullptr; };
            require(model.devices().size() == 13 && !created(0) && created(1) && created(2) && !created(3),
                    "Overview repeated the selected device or instantiated excess tiles");
            click(view, "devicesNav");
            require(created(0) && created(11) && !created(12), "Library did not bound the first page to twelve tiles");
            scrollToControl(view, "nextDevicePage");
            click(view, "nextDevicePage");
            require(!created(0) && created(12), "Second page did not replace the first page");
            scrollToControl(view, "deviceRow12");
            click(view, "deviceRow12");
            require(model.selectedIndex() == 12 && model.quality().value("fps").toInt() == 90, "Page two selected the wrong device or quality");
            capture("library-page-two");
            scrollToControl(view, "previousDevicePage");
            click(view, "previousDevicePage");
            require(created(0) && created(11) && !created(12), "Previous page did not restore the first twelve tiles");
            return finish("pagination", {{"fixture_devices", 13}, {"overview_tile_limit", 2}, {"library_tile_limit", 12},
                                         {"selected_index", model.selectedIndex()}, {"selected_fps", model.quality().value("fps").toInt()},
                                         {"last_page_replaced", true}, {"returned_to_first_page", true}});
        }
        require(model.demo() && model.devices().size() == 2, "Expected only synthetic demo devices");
        auto instantiated = [&](const QString &name) {
            return findItem(view.contentItem(), name, false) || view.findChild<QQuickItem *>(name)
                   || view.rootObject()->findChild<QQuickItem *>(name);
        };
        for (const auto &name : {"darkMode", "qualityAction", "chooseFps90", "sessionInspect"})
            require(!instantiated(name), QStringLiteral("Unused control instantiated at startup: ") + name);
        if (large) {
            require(QGuiApplication::font().pointSize() == 18, "Large-text fixture not applied");
            require(prefs.setProperty("darkMode", false), "Cannot select light appearance");
            capture("overview-narrow-light-large");
            keyboardActivate(view, "heroAction");
            require(view.rootObject()->property("detailOnly").toBool(), "Large-font device did not open");
            keyboardActivate(view, "qualityAction");
            require(model.editing(), "Large-font quality was not activated");
            view.resize(360, 440);
            QTest::qWait(240);
            auto *scroll = item(view, "qualityScroll");
            const qreal top = scroll->property("contentY").toReal();
            require(scroll->property("contentHeight").toReal() > scroll->height(), "Oversized quality sheet not scrollable");
            keyboardActivate(view, "chooseBitrate80000");
            const qreal scrolled = scroll->property("contentY").toReal();
            require(scrolled > top && model.quality().value("bitrateKbps").toInt() == 80000,
                    "Off-screen option did not scroll into view and activate");
            capture("quality-large-scrolled");
            click(view, "cancelQuality");
            require(!model.editing() && model.quality().value("bitrateKbps").toInt() == 20000, "Large-font cancel failed");
            return finish("large-font", {{"application_point_size", QGuiApplication::font().pointSize()},
                                          {"scroll_from", top}, {"scroll_to", scrolled}, {"focus_visible_on_activation", true},
                                          {"bitrate_after_cancel_kbps", model.quality().value("bitrateKbps").toInt()}});
        }
        require(!prefs.property("reducedMotion").toBool() && idleSwaps(view) == 0, "Default demo kept presenting idle frames");
        capture("overview-default");
        keyboardActivate(view, "overviewPresetAction");
        require(model.editing(), "Overview preset did not open the current device's draft");
        QTest::keyClick(&view, Qt::Key_Escape);
        require(QTest::qWaitFor([&] { return !model.editing() && view.activeFocusItem() == item(view,"overviewPresetAction"); }, 1000),
                "Preset Escape did not restore keyboard focus");
        click(view, "appearanceNav");
        capture("settings-dark");
        click(view, "darkMode");
        click(view, "overviewNav");
        view.resize(390, 700);
        QTest::qWait(240);
        capture("overview-narrow-light");
        view.resize(1180, 800);
        QTest::qWait(240);
        QJsonArray actions;
        actions.append(observeAction(view, "devicesNav", [&] { return view.rootObject()->property("page").toInt() == 1; }));
        click(view, "deviceRow1");
        require(model.selectedIndex() == 1 && model.quality().value("fps").toInt() == 75, "Historical demo device was not selected");
        capture("devices-wide");
        actions.append(observeAction(view, "connectAction", [&] { return findItem(view.contentItem(), "sessionInspect") != nullptr; }));
        QPointer<QQuickItem> inspector = findItem(view.contentItem(), "sessionInspect");
        require(!inspector->isEnabled(), "Demo must not contact a real host");
        capture("session-offline");
        click(view, "sessionClose");
        require(inspector.isNull() && view.activeFocusItem() == item(view, "connectAction"), "Connection modal or focus retained");
        actions.append(observeAction(view, "qualityAction", [&] { return model.editing(); }));
        require(model.editing(), "Quality draft not open");
        QPointer<QQuickItem> firstOption = item(view, "chooseFps90");
        actions.append(observeAction(view, "chooseFps90", [&] { return model.dirty(); }));
        require(model.dirty() && model.quality().value("fps").toInt() == 90, "FPS control did not edit the selected draft");
        capture("quality");
        auto *save = item(view, "saveQuality");
        const auto inside = centerOf(view, save);
        const auto outside = save->mapToScene(QPointF(save->width()/2, -10)).toPoint();
        require(!save->contains(save->mapFromScene(outside)), "Release location must be outside Save");
        QTest::mousePress(&view, Qt::LeftButton, Qt::NoModifier, inside);
        QTest::mouseMove(&view, outside);
        QTest::mouseRelease(&view, Qt::LeftButton, Qt::NoModifier, outside);
        QTest::qWait(200);
        require(model.editing() && model.dirty(), "Save committed despite the pointer leaving before release");
        QTest::keyClick(&view, Qt::Key_Escape);
        QTest::qWait(240);
        require(!model.editing() && model.quality().value("fps").toInt() == 75, "Escape changed saved quality");
        require(QTest::qWaitFor([&] { return firstOption.isNull() && !instantiated("chooseFps90"); }, 1000),
                "Closed quality option remained instantiated");
        require(view.activeFocusItem() == item(view, "qualityAction"), "Escape did not restore the opening control's focus");
        click(view, "qualityAction");
        actions.append(observeAction(view, "chooseResolution1280x720", [&] { return model.quality().value("height").toInt() == 720; }));
        require(model.quality().value("bitrateKbps").toInt() == 18500 && model.quality().value("fps").toInt() == 75,
                "Resolution changed an independent option");
        click(view, "chooseFps90");
        click(view, "cancelQuality");
        require(!model.editing() && model.quality().value("fps").toInt() == 75 && model.quality().value("height").toInt() == 900,
                "Cancel changed saved quality");
        click(view, "qualityAction");
        click(view, "chooseFps90");
        keyboardActivate(view, "saveQuality");
        require(!model.editing() && model.quality().value("fps").toInt() == 90 && model.quality().value("bitrateKbps").toInt() == 18500,
                "Confirmed independent quality was not preserved");
        actions.append(observeAction(view, "appearanceNav", [&] { return view.rootObject()->property("page").toInt() == 2; }));
        actions.append(observeAction(view, "darkMode", [&] { return prefs.property("darkMode").toBool(); }));
        require(prefs.property("darkMode").toBool() && !prefs.property("solidSurfaces").toBool()
                && !prefs.property("highContrast").toBool(), "Expected standard dark appearance");
        click(view, "overviewNav");
        capture("overview-dark-standard");
        click(view, "appearanceNav");
        click(view, "darkMode");
        click(view, "reduceMotion");
        click(view, "solidSurface");
        require(prefs.property("reducedMotion").toBool() && prefs.property("solidSurfaces").toBool(), "Accessibility preferences did not change");
        capture("appearance-solid");
        click(view, "darkMode");
        click(view, "highContrast");
        require(prefs.property("darkMode").toBool() && prefs.property("highContrast").toBool(), "Dark or high-contrast preference did not change");
        click(view, "overviewNav");
        capture("overview-dark");
        view.resize(390, 700);
        QTest::qWait(240);
        click(view, "compactDevices");
        click(view, "deviceRow0");
        require(model.selectedIndex() == 0 && !model.editing(), "Narrow selection failed");
        capture("devices-narrow");
        actions.append(observeAction(view, "backToDevices", [&] { return !view.rootObject()->property("detailOnly").toBool(); }));
        require(QTest::qWaitFor([&] { return view.activeFocusItem() == findItem(view.contentItem(), "deviceRow0"); }, 500),
                "Narrow device back did not restore focus");
        click(view, "compactOverview");
        capture("overview-narrow");
        click(view, "heroAction");
        click(view, "qualityAction");
        view.resize(360, 440);
        QTest::qWait(240);
        require(model.editing(), "Narrow device did not open its own quality sheet");
        capture("quality-minimum");
        click(view, "cancelQuality");
        require(!model.editing(), "Minimum window did not allow cancel");
        const int swaps = idleSwaps(view);
        require(swaps == 0, "Settled reduced-motion screen kept presenting frames");
        return finish("ui", {{"synthetic_devices", 2}, {"tab_and_space_confirmed", true}, {"escape_and_button_cancelled", true},
                             {"overview_preset_keyboard_open_cancel_return_focus", true}, {"default_graphite", true},
                             {"release_outside_did_not_commit", true}, {"unused_startup_controls_absent", true},
                             {"opened_quality_option_destroyed_on_close", true},
                             {"local_actions", actions}, {"timing_scope", "One event dispatch to observable Qt state, not compositor/display or remote input latency"},
                             {"default_idle_swaps_in_400ms", 0}, {"reduced_motion_idle_swaps_in_400ms", swaps},
                             {"scope", "Synthetic local control UI, not live media, production idle CPU, platform accessibility or hardware compositor acceptance"}});
    } catch (const std::exception &error) {
        qCritical("Studio review: %s", error.what());
        return 5;
    }
}

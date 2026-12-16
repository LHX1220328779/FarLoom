// SPDX-License-Identifier: GPL-3.0-or-later
(() => {
  "use strict";

  const invoke = (method, path, body) =>
    window.__TAURI_INTERNALS__.invoke("gtwall_bridge", { method, path, body });
  const notify = (type, payload) =>
    window.dispatchEvent(new CustomEvent("moon-bridge-event", { detail: { type, payload } }));

  window.MoonGUI = {
    async call(topic, request) {
      if (topic !== "bridge" || request?.windowId !== "main") {
        return { status: 501, body: "{}" };
      }
      return invoke(request.method, request.path, request.body ? JSON.parse(request.body) : {});
    },
  };

  let session;
  let previousLayout = "";
  let initialBounds = "";
  let scheduled = false;
  let observed;
  const sizes = new ResizeObserver(scheduleLayout);

  function scheduleLayout() {
    if (!scheduled && session) {
      scheduled = true;
      requestAnimationFrame(updateLayout);
    }
  }

  function updateLayout() {
    scheduled = false;
    if (!session) return;
    const video = [...document.querySelectorAll(".tile-screen[data-id]")]
      .find(element => element.dataset.id === session.peer);
    if (video !== observed) {
      sizes.disconnect();
      if (video) {
        sizes.observe(video);
        const body = video.closest(".wall-body");
        if (body) sizes.observe(body);
      }
      observed = video;
    }
    const box = video?.getBoundingClientRect();
    let rect = null;
    if (box && !document.hidden && box.width >= 320 && box.height >= 180
        && box.left >= 0 && box.top >= 0 && box.right <= innerWidth && box.bottom <= innerHeight) {
      const overlay = [...document.querySelectorAll('[aria-modal="true"], [role="menu"], .menu-pop, .popover')]
        .some(element => {
          const area = element.getBoundingClientRect();
          return area.width > 0 && area.height > 0 && area.right > box.left && area.left < box.right
            && area.bottom > box.top && area.top < box.bottom;
        });
      if (!overlay) {
        // A centered slot can start on a half pixel. Keep its full pixel size.
        rect = { x: Math.round(box.left), y: Math.round(box.top),
          width: Math.round(box.width), height: Math.round(box.height) };
      }
    }
    const tile = video?.closest('.tile[data-mode="focus"]');
    const screen = session.welcome?.screen;
    const layout = { slot: session.slot, rect };
    if (initialBounds !== null && rect && tile && screen?.w > 0 && screen?.h > 0) {
      // Focus is committed before GTWall removes the wall padding. Its tile is
      // already aspect-fitted, so measure the enclosing workspace separately.
      const body = tile.closest('html[data-zoomed] .wall[data-solo][data-session] .wall-body');
      if (body && body.clientWidth >= rect.width && body.clientHeight >= rect.height) {
        const available = { width: body.clientWidth, height: body.clientHeight };
        const bounds = JSON.stringify([innerWidth, innerHeight, available, rect]);
        if (initialBounds !== bounds) {
          initialBounds = bounds;
          scheduleLayout();
          return;
        }
        layout.available = available;
        initialBounds = null;
      }
    }
    const key = JSON.stringify(layout);
    if (key !== previousLayout) {
      previousLayout = key;
      invoke("POST", "/api/farloom/layout", layout).catch(() => {
        if (previousLayout === key) previousLayout = "";
        if (layout.available && session?.slot === layout.slot) initialBounds = "";
      });
    }
  }

  window.farloomSession = ({ sessions, guests, online }) => {
    const previous = session;
    session = sessions[0];
    if (session?.slot !== previous?.slot) initialBounds = "";
    if (previous && !session) {
      sizes.disconnect();
      observed = undefined;
      previousLayout = "";
      notify("ui-relay", { to: "main", type: "closeScreen", id: previous.peer });
    }
    notify("wall-guests", guests);
    notify("wall-sessions", sessions);
    notify("wall-net", { state: online ? "online" : "off" });
    scheduleLayout();
  };

  function markDeviceCodeForm() {
    for (const password of document.querySelectorAll('.guest-form input[placeholder="临时密码或固定密码"]')) {
      password.type = "password";
      const form = password.form;
      if (form && !form.querySelector("[data-farloom-device-code]")) {
        const hint = document.createElement("p");
        hint.className = "remote-custom-rules";
        hint.dataset.farloomDeviceCode = "";
        hint.textContent = "使用 FarLoom 被控端显示的设备 ID 和授权码。";
        form.prepend(hint);
      }
    }
  }

  document.addEventListener("DOMContentLoaded", () => {
    document.documentElement.dataset.hostPlatform = "linux";
    const style = document.createElement("style");
    style.textContent = ".guest-remember { display: none !important; }";
    document.head.append(style);
    new MutationObserver(changes => {
      if (changes.some(change => change.type === "childList" && change.addedNodes.length))
        markDeviceCodeForm();
      scheduleLayout();
    }).observe(document.documentElement, {
      subtree: true, childList: true, attributes: true,
      attributeFilter: ["class", "data-mode", "data-status", "data-view", "hidden", "aria-modal",
        "data-zoomed", "data-solo", "data-session"],
    });
    markDeviceCodeForm();
    scheduleLayout();
  });
  window.addEventListener("resize", scheduleLayout);
  document.addEventListener("scroll", scheduleLayout, true);
  document.addEventListener("visibilitychange", scheduleLayout);
})();

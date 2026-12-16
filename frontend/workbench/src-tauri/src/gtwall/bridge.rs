// SPDX-License-Identifier: GPL-3.0-or-later
use super::Shared;
use farloom_core::Workbench;
use serde_json::{json, Value};
use std::time::{Duration, Instant};

enum Phase {
    Connecting,
    Live,
    Ended(String),
}

struct Attempt {
    slot: u64,
    fitted: bool,
    target: String,
    phase: Phase,
    name: String,
}

impl Attempt {
    fn peer(&self) -> String {
        format!("farloom-{}", self.slot)
    }
}

pub struct Bridge {
    core: Workbench,
    state: Value,
    channel: u64,
    next_id: u64,
    next_slot: u64,
    attempt: Option<Attempt>,
    last_notice: Value,
    closing: bool,
}

pub fn ok(data: Value) -> Value {
    reply(200, data)
}

fn reply(status: u16, data: Value) -> Value {
    json!({"status":status, "body":data.to_string()})
}

fn error(status: u16, message: &str) -> Value {
    reply(status, json!({"success":false, "message":message}))
}

impl Bridge {
    pub fn new(mut core: Workbench) -> Result<Self, String> {
        let ready = core.dispatch("main", &json!({"action":"ready","id":1}))?;
        if ready["ok"] != true {
            return Err("FarLoom 会话工作台启动失败".into());
        }
        Ok(Self {
            core,
            state: ready["state"].clone(),
            channel: ready["channel"].as_u64().ok_or("会话通道无效")?,
            next_id: 2,
            next_slot: 1,
            attempt: None,
            last_notice: Value::Null,
            closing: false,
        })
    }

    fn command(&mut self, action: &str, fields: Value) -> Result<(), String> {
        let mut packet = fields;
        packet["action"] = json!(action);
        packet["channel"] = json!(self.channel);
        packet["id"] = json!(self.next_id);
        self.next_id += 1;
        let result = self.core.dispatch("main", &packet)?;
        self.state = result["state"].clone();
        if result["ok"] == true {
            Ok(())
        } else {
            Err(self.state["error"].as_str().filter(|s| !s.is_empty())
                .unwrap_or("会话操作失败").to_owned())
        }
    }

    fn start(&mut self, body: &Value) -> Result<u64, String> {
        if self.closing || self.state["account"]["connecting"] == true
            || self.state["session"]["busy"] == true
            || self.attempt.as_ref().is_some_and(|a| !matches!(a.phase, Phase::Ended(_))) {
            return Err("请先结束当前连接".into());
        }
        if self.state["account"]["pairingReady"] != true {
            return Err(self.state["account"]["pairingMessage"].as_str()
                .unwrap_or("设备服务尚未就绪").to_owned());
        }
        let target = body["code"].as_str()
            .filter(|code| code.len() == 9 && code.bytes().all(|b| b.is_ascii_digit()))
            .ok_or("请输入九位 FarLoom 设备 ID")?;
        let password = body["password"].as_str().ok_or("请输入 FarLoom 授权码")?;
        let mode = if password.len() == 6 && password.bytes().all(|b| b.is_ascii_digit()) {
            "temporary"
        } else {
            "permanent"
        };
        // Apply an explicit session preference using the same validation as Workbench.
        // An unset value leaves the standard assistance defaults untouched.
        if let Some(value) = std::env::var_os("FARLOOM_GTWALL_FPS") {
            let fps = match value.to_str() {
                Some("30") => 30,
                Some("60") => 60,
                Some("90") => 90,
                Some("120") => 120,
                _ => return Err("远程协助帧率应为 30、60、90 或 120 FPS".into()),
            };
            let mut draft = self.state["account"]["assistanceQuality"].clone();
            if !draft.is_object() {
                return Err("暂时无法读取远程协助画质设置".into());
            }
            draft["fps"] = json!(fps);
            self.command("account.assistQuality", json!({"draft": draft}))?;
        }
        self.command("account.connect", json!({"target":target, "password":password, "mode":mode}))?;
        let slot = self.next_slot;
        self.next_slot += 1;
        self.attempt = Some(Attempt {
            slot, fitted: false, target: target.into(), phase: Phase::Connecting, name: String::new(),
        });
        Ok(slot)
    }

    fn end(&mut self, reason: &str) -> Result<(), String> {
        if let Some(attempt) = &mut self.attempt {
            if !matches!(attempt.phase, Phase::Ended(_)) {
                attempt.phase = Phase::Ended(reason.to_owned());
                self.command("account.disconnect", json!({}))?;
            }
        }
        Ok(())
    }

    pub fn request_close(&mut self) {
        if self.closing {
            return;
        }
        self.closing = true;
        let _ = self.end("主控端已退出");
        self.state = self.core.request_close()["state"].clone();
    }

    pub fn finish_close(&mut self) -> bool {
        self.closing && self.core.exit_ready() && self.core.close().is_ok()
    }

    fn live(&self) -> Option<&Attempt> {
        self.attempt.as_ref().filter(|attempt| matches!(attempt.phase, Phase::Live))
    }

    pub fn live_slot(&self) -> Option<u64> {
        self.live().map(|attempt| attempt.slot)
    }

    pub fn take_initial_size(&mut self) -> Option<super::Size> {
        let attempt = self.attempt.as_mut()?;
        if attempt.fitted || !matches!(attempt.phase, Phase::Live) {
            return None;
        }
        // Live requires a presented decoded frame of the exact requested size.
        let size: super::Size = serde_json::from_value(self.state["session"]["quality"].clone()).ok()?;
        if size.width <= 0 || size.height <= 0 {
            return None;
        }
        attempt.fitted = true;
        Some(size)
    }

    fn sessions(&self) -> Value {
        let Some(attempt) = self.live() else { return json!([]) };
        let screen = &self.state["session"]["quality"];
        json!([{
            "peer":attempt.peer(), "slot":attempt.slot, "mode":"view", "state":"live",
            "welcome":{"name":attempt.name, "screen":{"w":screen["width"], "h":screen["height"]},
                       "control":true, "caps":[], "monitors":[]}
        }])
    }

    fn guests(&self) -> Value {
        self.live().map_or_else(|| json!([]), |attempt| {
            json!([{"id":attempt.peer(), "name":attempt.name, "code":attempt.target}])
        })
    }

    fn app_state(&self) -> Value {
        json!({
            "name":"GT远程 · FarLoom", "version":"1.17.80", "caps":["access"], "dev":false, "admin":false,
            // The shipped UI opens its local workspace when loggedIn is true.
            // No GTWall login, account token or hosting permission is supplied.
            "account":{"loggedIn":true, "ready":false, "user":{"id":"","nickname":"FarLoom"},
                       "plan":{"active":false}, "deviceName":"FarLoom Ubuntu"},
            "net":{"state":if self.state["account"]["pairingReady"] == true { "online" } else { "off" }},
            "settings":{"allowControl":false, "allowPassword":false, "particles":false,
                        "deviceName":"FarLoom Ubuntu"},
            "driver":{}, "media":{}, "control":{"peers":[],"keyboard":false,"relative":false},
            "window":{"maximized":false,"fullscreen":false}, "viewers":[], "guests":self.guests(),
        })
    }

    pub fn route(&mut self, method: &str, path: &str, body: &Value) -> Value {
        match (method, path) {
            ("GET", "/api/app/state") => ok(self.app_state()),
            ("GET", "/api/update") => ok(json!({"state":"idle"})),
            ("GET", "/api/files") => ok(json!({"transfers":[]})),
            ("GET", "/api/wall/devices") => ok(json!({"devices":[]})),
            ("GET", "/api/wall/sessions") => ok(json!({"sessions":self.sessions()})),
            ("POST", "/api/app/ping") => ok(json!({"success":true})),
            ("POST", "/api/wall/open") => {
                match self.live().filter(|attempt| body["id"] == attempt.peer()) {
                    Some(attempt) => ok(json!({"success":true,"slot":attempt.slot})),
                    None => error(409, "请在远程协助中输入新的 FarLoom 授权码"),
                }
            }
            ("POST", "/api/wall/close" | "/api/wall/guest/forget") => {
                if self.attempt.as_ref().is_some_and(|attempt|
                    body["id"] == attempt.peer() || (path == "/api/wall/close" && body["all"] == true)
                ) {
                    if let Err(message) = self.end("已断开远控") {
                        return error(409, &message);
                    }
                }
                ok(json!({"success":true}))
            }
            ("POST", "/api/wall/control") if self.live().is_some() => {
                // Input is bound to SDL focus in the active native session.
                ok(json!({"success":true}))
            }
            _ => error(501, "此 Ubuntu 候选支持 FarLoom 设备码通道和远程画面基本操作"),
        }
    }

    pub fn poll(&mut self) -> Option<Value> {
        if let Some(update) = self.core.poll() {
            self.state = update["state"].clone();
        }
        let session = &self.state["session"];
        let account = &self.state["account"];
        if let Some(attempt) = &mut self.attempt {
            match attempt.phase {
                Phase::Connecting => {
                    if session["rendered"] == true && session["stopping"] != true
                        && account["connectionPhase"] == "connected" {
                        attempt.name = session["targetName"].as_str()
                            .unwrap_or("FarLoom 被控端").to_owned();
                        attempt.phase = Phase::Live;
                    } else if session["failed"] == true || (account["connecting"] != true
                        && matches!(account["connectionPhase"].as_str(), Some("failed" | "cancelled" | "idle"))) {
                        let message = [&session["detail"], &account["error"], &self.state["error"]]
                            .into_iter().filter_map(Value::as_str).find(|s| !s.is_empty())
                            .unwrap_or("未能建立 FarLoom 远控会话");
                        attempt.phase = Phase::Ended(message.to_owned());
                    }
                }
                Phase::Live if session["recovering"] == true => {}
                Phase::Live if session["rendered"] != true || session["stopping"] == true => {
                    attempt.phase = Phase::Ended("远控会话已结束，请使用有效授权码重新连接".into());
                }
                _ => {}
            }
        }
        let notice = json!({"slot":self.live_slot(), "sessions":self.sessions(), "guests":self.guests(),
                            "online":account["pairingReady"] == true});
        if notice == self.last_notice {
            return None;
        }
        self.last_notice = notice.clone();
        Some(notice)
    }
}

pub async fn connect(shared: Shared, body: Value) -> Result<Value, String> {
    let slot = match shared.lock().map_err(|_| "会话状态不可用")?.start(&body) {
        Ok(slot) => slot,
        Err(message) => return Ok(error(409, &message)),
    };
    drop(body);
    tauri::async_runtime::spawn_blocking(move || {
        let deadline = Instant::now() + Duration::from_secs(55);
        loop {
            {
                let mut bridge = shared.lock().map_err(|_| "会话状态不可用")?;
                let Some(attempt) = bridge.attempt.as_ref().filter(|attempt| attempt.slot == slot) else {
                    return Ok(error(409, "当前连接已结束"));
                };
                match &attempt.phase {
                    Phase::Live => return Ok(ok(json!({"success":true,"id":attempt.peer(),"name":attempt.name}))),
                    Phase::Ended(message) => return Ok(error(409, message)),
                    Phase::Connecting => {}
                }
                if Instant::now() >= deadline {
                    let _ = bridge.end("等待远程画面超时");
                    return Ok(error(408, "等待远程画面超时，请重新取得授权码"));
                }
            }
            std::thread::sleep(Duration::from_millis(50));
        }
    }).await.map_err(|_| "设备码连接操作未完成")?
}

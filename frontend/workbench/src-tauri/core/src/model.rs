use serde_json::{json, Value};
use std::{collections::HashSet, net::Ipv4Addr};

#[derive(Clone)]
pub struct Device {
    pub name: String,
    pub address: String,
    pub settings: Value,
}

pub fn new_record(name: &str, endpoint: &str) -> Result<Value, String> {
    let endpoint = address(&Value::String(endpoint.into()))?;
    let mut settings = profile(&Value::String("balanced".into()))?;
    settings["bitrate_kbps"] = 20000.into();
    let name = if name.trim().is_empty() {
        endpoint.chars().take(64).collect::<String>()
    } else {
        name.trim().into()
    };
    let record = json!({"name":name,"address":endpoint,"profile":"balanced","settings":settings});
    device(&record)?;
    Ok(record)
}

pub fn integer(value: &Value, low: i64, high: i64) -> Result<i64, String> {
    let n = value.as_f64().ok_or("整数字段无效")?;
    if n.fract() != 0. || n < low as f64 || n > high as f64 {
        return Err("整数字段超出范围".into());
    }
    Ok(n as i64)
}
fn text(value: &Value, limit: usize) -> Result<&str, String> {
    let text = value.as_str().ok_or("文本字段类型无效")?;
    if text.trim().is_empty() || text.len() > limit || text.chars().any(|c| c.is_control() ||
        matches!(c, '\u{200b}'..='\u{200f}' | '\u{202a}'..='\u{202e}' | '\u{2060}'..='\u{206f}' | '\u{feff}')) {
        return Err("文本字段为空、过长或含控制字符".into());
    }
    Ok(text)
}
fn address(value: &Value) -> Result<String, String> {
    let mut address = text(value, 256)?.trim().to_ascii_lowercase();
    if address.ends_with('.') {
        address.pop();
    }
    if let Ok(ip) = address.parse::<Ipv4Addr>() {
        let [a, b, _, _] = ip.octets();
        if !(a == 10
            || a == 127
            || a == 172 && (16..32).contains(&b)
            || a == 192 && b == 168
            || a == 100 && (64..128).contains(&b))
        {
            return Err("设备地址不是已知私网 IPv4".into());
        }
        return Ok(ip.to_string());
    }
    let labels: Vec<_> = address.split('.').collect();
    if address.len() > 253
        || labels.len() > 1 && !address.ends_with(".local") && !address.ends_with(".ts.net")
        || labels
            .iter()
            .all(|label| label.bytes().all(|c| c.is_ascii_digit()))
        || labels.iter().any(|label| {
            label.is_empty()
                || label.len() > 63
                || label.starts_with('-')
                || label.ends_with('-')
                || !label
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || c == b'-')
        })
    {
        return Err("设备地址无效".into());
    }
    Ok(address)
}
fn profile(value: &Value) -> Result<Value, String> {
    let (width, height, fps, bitrate, codec) = match value.as_str().unwrap_or("balanced") {
        "balanced" => (1920, 1080, 60, 18000, "H.264"),
        "fast" => (1920, 1080, 120, 32000, "auto"),
        "quality" => (2560, 1440, 60, 35000, "auto"),
        "ultra" => (2560, 1440, 120, 50000, "auto"),
        "uhd" => (3840, 2160, 60, 80000, "auto"),
        "relay" => (1280, 720, 30, 4000, "H.264"),
        _ => return Err("未知历史画质档位".into()),
    };
    Ok(
        json!({"width":width,"height":height,"fps":fps,"bitrate_kbps":bitrate,"codec":codec,
        "decoder":"auto","display_mode":"fullscreen","audio_config":"stereo","system_keys":"fullscreen",
        "frame_pacing":true,"vsync":true,"audio_on_host":false,"stats":false}),
    )
}
fn settings(value: &Value) -> Result<(), String> {
    if !value.is_object() {
        return Err("连接设置无效".into());
    }
    integer(&value["width"], 256, 8192)?;
    integer(&value["height"], 256, 8192)?;
    integer(&value["fps"], 10, 480)?;
    let bitrate = integer(&value["bitrate_kbps"], 500, 500000)?;
    for (key, allowed) in [
        ("codec", &["auto", "H.264", "HEVC", "AV1"][..]),
        ("decoder", &["auto", "hardware", "software"]),
        ("display_mode", &["fullscreen", "windowed", "borderless"]),
        ("audio_config", &["stereo", "5.1-surround", "7.1-surround"]),
        ("system_keys", &["never", "fullscreen", "always"]),
    ] {
        if !value[key].as_str().is_some_and(|v| allowed.contains(&v)) {
            return Err("连接选项无效".into());
        }
    }
    for key in ["frame_pacing", "vsync", "audio_on_host", "stats"] {
        if !value[key].is_boolean() {
            return Err("连接开关无效".into());
        }
    }
    if value.get("auto_bitrate").is_some_and(|v| !v.is_boolean()) {
        return Err("自动码率开关无效".into());
    }
    if let Some(floor) = value.get("auto_bitrate_floor_kbps") {
        integer(floor, 1, bitrate)?;
    }
    Ok(())
}
pub fn device(record: &Value) -> Result<Device, String> {
    let name = text(&record["name"], 256)?.trim();
    if name.encode_utf16().count() > 64 {
        return Err("设备名称过长".into());
    }
    if let Some(id) = record.get("native_host_uuid") {
        let id = text(id, 128)?;
        if !id
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"_.:-".contains(&c))
        {
            return Err("设备身份无效".into());
        }
    }
    if let Some(p) = record.get("profile") {
        text(p, 256)?;
    }
    let defaults = profile(&record["profile"])?;
    let saved = record.get("settings").cloned().unwrap_or(defaults);
    settings(&saved)?;
    Ok(Device {
        name: name.into(),
        address: address(&record["address"])?,
        settings: saved,
    })
}
pub fn devices(root: &Value) -> Result<Vec<Device>, String> {
    integer(&root["version"], 1, 2)?;
    let rows = root["devices"].as_array().ok_or("设备库格式无效")?;
    let mut seen = HashSet::new();
    rows.iter()
        .map(|row| {
            let d = device(row)?;
            if !seen.insert(d.address.clone()) {
                return Err("设备库含重复地址".into());
            }
            Ok(d)
        })
        .collect()
}
pub fn quality(settings: &Value) -> Value {
    let rate = integer(&settings["bitrate_kbps"], 500, 500000).unwrap();
    let floor = settings
        .get("auto_bitrate_floor_kbps")
        .map(|v| integer(v, 1, rate).unwrap())
        .unwrap_or(4000.min(rate));
    json!({"width":settings["width"],"height":settings["height"],"fps":settings["fps"],"bitrateKbps":settings["bitrate_kbps"],
        "hostAudio":settings["audio_on_host"],"autoBitrate":settings["auto_bitrate"].as_bool().unwrap_or(false),
        "autoBitrateFloorKbps":floor})
}
const RESOLUTIONS: [(i64, i64, &str); 4] = [
    (1280, 720, "720P"),
    (1920, 1080, "1080P"),
    (2560, 1440, "2K"),
    (3840, 2160, "4K"),
];
const FPS: [i64; 4] = [30, 60, 90, 120];
const RATES: [i64; 9] = [4000, 6000, 10000, 15000, 20000, 30000, 40000, 60000, 80000];
pub fn choices(settings: &Value) -> Value {
    let width = integer(&settings["width"], 256, 8192).unwrap();
    let height = integer(&settings["height"], 256, 8192).unwrap();
    let mut resolutions: Vec<Value> = RESOLUTIONS
        .iter()
        .map(|(w, h, label)| json!({"label":label,"value":format!("{w}x{h}")}))
        .collect();
    if !RESOLUTIONS
        .iter()
        .any(|(w, h, _)| (*w, *h) == (width, height))
    {
        resolutions.push(json!({"label":format!("{width} × {height}（历史）"),"value":format!("{width}x{height}")}));
    }
    let rates = |presets: &[i64], key: &str, unit: &str, divisor: f64| {
        let saved = integer(&settings[key], 1, 500000).unwrap();
        let mut values = presets.to_vec();
        if !values.contains(&saved) {
            values.push(saved);
        }
        values.into_iter().map(|v| json!({"label":format!("{} {unit}{}",v as f64 / divisor,if presets.contains(&v) {""} else {"（历史）"}),"value":v.to_string()})).collect::<Vec<_>>()
    };
    json!({"resolution":resolutions,"fps":rates(&FPS,"fps","fps",1.),"bitrate":rates(&RATES,"bitrate_kbps","Mbps",1000.)})
}
pub fn apply(saved: &Value, draft: &Value) -> Result<Value, String> {
    let object = draft.as_object().ok_or("画质选项无效")?;
    if object.keys().any(|k| {
        ![
            "width",
            "height",
            "fps",
            "bitrateKbps",
            "hostAudio",
            "autoBitrate",
            "autoBitrateFloorKbps",
        ]
        .contains(&k.as_str())
    }) {
        return Err("包含未知画质选项".into());
    }
    let w = integer(&draft["width"], 256, 8192)?;
    let h = integer(&draft["height"], 256, 8192)?;
    let fps = integer(&draft["fps"], 10, 480)?;
    let rate = integer(&draft["bitrateKbps"], 500, 500000)?;
    if (!RESOLUTIONS.iter().any(|(x, y, _)| (*x, *y) == (w, h))
        && (w, h)
            != (
                integer(&saved["width"], 256, 8192)?,
                integer(&saved["height"], 256, 8192)?,
            ))
        || !FPS.contains(&fps) && fps != integer(&saved["fps"], 10, 480)?
        || !RATES.contains(&rate) && rate != integer(&saved["bitrate_kbps"], 500, 500000)?
    {
        return Err("请选择已有画质选项".into());
    }
    if !draft["hostAudio"].is_boolean() || draft.get("autoBitrate").is_some_and(|v| !v.is_boolean())
    {
        return Err("画质开关无效".into());
    }
    let mut next = saved.clone();
    for (key, value) in [
        ("width", w),
        ("height", h),
        ("fps", fps),
        ("bitrate_kbps", rate),
    ] {
        next[key] = value.into();
    }
    next["audio_on_host"] = draft["hostAudio"].clone();
    if let Some(enabled) = draft.get("autoBitrate") {
        if enabled == true || next.get("auto_bitrate").is_some() {
            next["auto_bitrate"] = enabled.clone();
        }
    }
    if let Some(floor) = next.get("auto_bitrate_floor_kbps") {
        next["auto_bitrate_floor_kbps"] = integer(floor, 1, 500000)?.min(rate).into();
    }
    if let Some(floor) = draft.get("autoBitrateFloorKbps") {
        let floor = integer(floor, 1, rate)?;
        if floor
            != next["auto_bitrate_floor_kbps"]
                .as_i64()
                .unwrap_or(4000.min(rate))
        {
            next["auto_bitrate_floor_kbps"] = floor.into();
        }
    }
    settings(&next)?;
    Ok(next)
}

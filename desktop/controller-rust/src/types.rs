use crate::{
    check,
    crypto::{self, Secret},
    Result,
};
use serde_json::{json, Value};
use std::io::Write;
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc,
};

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RequestIdentity {
    pub request_id: String,
    pub generation: u64,
    pub consent_generation: u64,
}
impl RequestIdentity {
    pub(crate) fn validate(&self) -> Result<()> {
        check(
            !self.request_id.is_empty()
                && self.request_id.len() <= 128
                && self
                    .request_id
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"-_.:".contains(&c)),
            "原生请求标识无效",
        )?;
        check(
            (1..=9007199254740991).contains(&self.generation)
                && (1..=9007199254740991).contains(&self.consent_generation),
            "会话或同意代次无效",
        )
    }
}
/// Created by the native UI owner from its current, explicit application choice/confirmation.
/// Never Deserialize this type from a WebView's purported authorization flags.
#[derive(Clone, Debug)]
pub enum ConnectConsent {
    Launch {
        app_id: i32,
        app_name: String,
    },
    Resume {
        app_id: i32,
        app_name: String,
        confirmed_generation: u64,
    },
}
impl ConnectConsent {
    pub(crate) fn app(&self) -> (i32, &str) {
        match self {
            Self::Launch { app_id, app_name }
            | Self::Resume {
                app_id, app_name, ..
            } => (*app_id, app_name),
        }
    }
    pub(crate) fn resume(&self) -> bool {
        matches!(self, Self::Resume { .. })
    }
    pub(crate) fn validate(&self, request: &RequestIdentity) -> Result<()> {
        let (id, name) = self.app();
        check(
            id != 0 && name.len() <= 512 && !name.chars().any(char::is_control),
            "所选应用标识或名称无效",
        )?;
        if let Self::Resume {
            confirmed_generation,
            ..
        } = self
        {
            check(
                *confirmed_generation == request.consent_generation,
                "恢复同意已过期",
            )?;
        }
        Ok(())
    }
}
/// The native shell may display this temporary PIN only in the current explicit pairing panel.
/// It must clear that separate UI value on cancellation/completion; the module never publishes it.
pub struct PairingCode(Secret);
impl PairingCode {
    pub fn new(pin: &str) -> Result<Self> {
        check(
            pin.len() == 4 && pin.bytes().all(|c| c.is_ascii_digit()),
            "配对码必须为四位数字",
        )?;
        Ok(Self(Secret(pin.as_bytes().to_vec())))
    }
    pub(crate) fn bytes(&self) -> &[u8] {
        &self.0 .0
    }
}
#[derive(Clone, Debug)]
pub struct BootstrapBinding {
    pub request: RequestIdentity,
    pub command: String,
    pub host_uuid: String,
    pub app_id: i32,
    pub width: u32,
    pub height: u32,
    pub codec: String,
}
/// No Debug/Serialize and no public JSON getter. Consumed once into the native viewer pipe.
pub struct ViewerBootstrap {
    pub(crate) bytes: Secret,
    pub(crate) binding: BootstrapBinding,
    pub(crate) cancelled: Arc<AtomicBool>,
}
impl ViewerBootstrap {
    pub fn binding(&self) -> &BootstrapBinding {
        &self.binding
    }
    pub fn write_to(self, writer: &mut impl Write) -> Result<()> {
        check(
            !self.cancelled.load(Ordering::Acquire),
            "会话已取消，未交付启动数据",
        )?;
        check(
            self.bytes.0.len() <= 16385 && self.bytes.0.last() == Some(&b'\n'),
            "原生启动记录大小无效",
        )?;
        writer
            .write_all(&self.bytes.0)
            .map_err(|_| "无法交付原生启动记录；请停止该查看器")?;
        check(
            !self.cancelled.load(Ordering::Acquire),
            "会话交付期间已取消；请停止该查看器",
        )
    }
}
#[derive(Clone, Debug)]
pub struct PairResult {
    pub request: RequestIdentity,
    pub address: String,
    pub host_uuid: String,
}

pub(crate) struct ViewerCaps {
    pub query: String,
    pub decoder_modes: Vec<String>,
}
impl ViewerCaps {
    pub fn parse(value: &Value) -> Result<Self> {
        check(
            value["protocol"] == "farloom-native"
                && value["protocol_version"] == 1
                && value["backend"] == "farloom-noqt-viewer"
                && value["viewer_protocol"] == 1
                && value["requires_native_authorized_launch"] == true,
            "查看器能力合同不兼容",
        )?;
        let query = value["launch_url_query_parameters"]
            .as_str()
            .ok_or("缺少查看器 launch 能力片段")?;
        check(
            query.starts_with('&')
                && query.len() <= 1024
                && !query.bytes().any(|c| c <= 32 || c >= 127),
            "查看器 launch 能力片段无效",
        )?;
        // Validate without rewriting: the exact fragment received from this viewer goes on the wire.
        let mut keys = std::collections::HashSet::new();
        for pair in query[1..].split('&') {
            let (key, value) = pair.split_once('=').ok_or("查看器 launch 能力片段无效")?;
            check(
                key == "corever"
                    && keys.insert(key)
                    && !value.is_empty()
                    && value.bytes().all(|c| c.is_ascii_digit()),
                "查看器 launch 扩展尚不支持或覆盖了受保护参数",
            )?;
        }
        check(keys.contains("corever"), "查看器未提供 common-C 核心版本")?;
        Ok(Self {
            query: query.into(),
            decoder_modes: value["decoder_modes"].as_array().map(|a|a.iter().filter_map(Value::as_str)
                .filter(|s|matches!(*s,"software"|"auto"|"vaapi"|"cuda")).map(String::from).collect()).unwrap_or_default(),
        })
    }
}
pub(crate) struct StreamOptions {
    pub width: u32,
    pub height: u32,
    pub fps: u32,
    pub bitrate: u32,
    pub codec: String,
    pub host_audio: bool,
    pub local_audio: bool,
    pub packet: u32,
    pub decoder: String,
    pub auto_bitrate: bool,
    pub auto_bitrate_floor_kbps: u32,
}
impl StreamOptions {
    pub fn from_record(record: &Value, codec_modes: u32) -> Result<Self> {
        let s = &record["settings"];
        let number = |key: &str, default: u64, min: u64, max: u64| -> Result<u32> {
            let n = match s.get(key) {
                None => default,
                Some(v) => v.as_u64().ok_or("画质参数不是整数")?,
            };
            check((min..=max).contains(&n), "请求画质超出当前查看器范围")?;
            Ok(n as u32)
        };
        let width = number("width", 1920, 2, 7680)?;
        let height = number("height", 1080, 2, 4320)?;
        crate::validate_video_resolution(width, height)?;
        check(
            width % 2 == 0 && height % 2 == 0,
            "当前查看器要求偶数采集尺寸",
        )?;
        let requested = s.get("codec").and_then(Value::as_str).unwrap_or("auto");
        let codec = match requested {
            "auto" => {
                if codec_modes & 256 != 0 {
                    "hevc"
                } else {
                    "h264"
                }
            }
            "h264" | "H.264" => "h264",
            "hevc" | "HEVC" => "hevc",
            _ => return Err("请求的编码格式尚未迁移".into()),
        };
        check(
            codec_modes & if codec == "hevc" { 256 } else { 1 } != 0,
            "主机未广告所选编码格式",
        )?;
        check(
            matches!(
                s.get("decoder").and_then(Value::as_str).unwrap_or("auto"),
                "auto" | "software" | "vaapi" | "cuda"
            ),
            "旧的 hardware 选项未指定解码后端，请选择 auto、software、vaapi 或 cuda 后重试",
        )?;
        for key in ["hdr", "yuv444"] {
            check(
                s.get(key).is_none_or(|v| v == false),
                "请求的 HDR 或4:4:4能力尚未迁移",
            )?;
        }
        check(
            s.get("audio_config").is_none_or(|v| v == "stereo"),
            "当前查看器仅支持立体声",
        )?;
        let boolean = |key: &str, default: bool| -> Result<bool> {
            match s.get(key) {
                None => Ok(default),
                Some(v) => v.as_bool().ok_or_else(|| "声音配置类型无效".into()),
            }
        };
        Ok(Self {
            width,
            height,
            fps: number("fps", 60, 1, 120)?,
            bitrate: number("bitrate_kbps", 20000, 1000, 150000)?,
            codec: codec.into(),
            host_audio: boolean("audio_on_host", false)?,
            local_audio: boolean("local_audio", true)?,
            packet: number("packet_size", 1024, 512, 1024)?,
            decoder: s.get("decoder").and_then(Value::as_str).unwrap_or("software").into(),
            auto_bitrate: boolean("auto_bitrate", false)?,
            auto_bitrate_floor_kbps: number("auto_bitrate_floor_kbps", 4000, 1, 150000)?.min(number("bitrate_kbps", 20000, 1000, 150000)?),
        })
    }
    pub fn public(&self) -> Value {
        json!({"width":self.width,"height":self.height,"fps":self.fps,"bitrate_kbps":self.bitrate,"codec":self.codec,"decoder":self.decoder,"local_audio":self.local_audio,"host_audio":self.host_audio,
          "auto_bitrate":self.auto_bitrate,"auto_bitrate_floor_kbps":self.auto_bitrate_floor_kbps})
    }
}
pub(crate) fn bootstrap(
    binding: BootstrapBinding,
    server: Value,
    stream: &StreamOptions,
    key: &[u8; 16],
    iv: &[u8; 16],
    cancelled: Arc<AtomicBool>,
) -> Result<ViewerBootstrap> {
    check(!cancelled.load(Ordering::Acquire), "会话已取消")?;
    let mut value = json!({"protocol":"farloom-noqt-viewer","protocol_version":1,"command":binding.command,
        "request_id":binding.request.request_id,"generation":binding.request.generation,
        "authorization":{"host_uuid":binding.host_uuid,"app_id":binding.app_id,"consent_generation":binding.request.consent_generation,
            "paired":true,"tls_pin_verified":true},"server":server,
        "stream":{"width":stream.width,"height":stream.height,"fps":stream.fps,"bitrate_kbps":stream.bitrate,"codec":stream.codec,
            "packet_size":stream.packet,"local_audio":stream.local_audio,"decoder":stream.decoder,"remote_input_key":crypto::hex(key),"remote_input_iv":crypto::hex(iv)}});
    if stream.decoder.is_empty() { value["stream"].as_object_mut().unwrap().remove("decoder"); }
    let mut bytes = serde_json::to_vec(&value).map_err(|_| "原生启动数据编码失败")?;
    check(bytes.len() <= 16384, "原生启动数据过大")?;
    bytes.push(b'\n');
    Ok(ViewerBootstrap {
        bytes: Secret(bytes),
        binding,
        cancelled,
    })
}

#[cfg(test)]
mod minimum_resolution_tests {
    use super::*;
    #[test]
    fn automatic_bitrate_keeps_normal_launch_format_and_preferences() {
        let s=StreamOptions::from_record(&json!({"settings":{"width":2560,"height":1440,"fps":90,
            "bitrate_kbps":40000,"auto_bitrate":true,"auto_bitrate_floor_kbps":6000}}),257).unwrap();
        assert_eq!((s.width,s.height,s.fps,s.bitrate),(2560,1440,90,40000));
        assert_eq!(s.public()["auto_bitrate"],true);
        assert_eq!(s.public()["auto_bitrate_floor_kbps"],6000);
        assert_eq!(StreamOptions::from_record(&json!({"settings":{}}),257).unwrap().public()["auto_bitrate"],false);
    }
    #[test]
    fn minimum_resolution_requires_an_explicit_supported_tier() {
        for (w,h) in [(640,360),(1280,720),(1600,900),(1920,1200),(2560,1080),(7680,4320)] {
            let r=json!({"settings":{"width":w,"height":h}});
            assert!(StreamOptions::from_record(&r,257).err().unwrap().contains("1080P"));
        }
        for (w,h) in [(1920,1080),(2560,1440),(3840,2160)] {
            let r=json!({"settings":{"width":w,"height":h,"fps":90,"bitrate_kbps":18500}});
            let s=StreamOptions::from_record(&r,257).unwrap();
            assert_eq!((s.width,s.height,s.fps,s.bitrate),(w,h,90,18500));
        }
        let s=StreamOptions::from_record(&json!({"settings":{}}),257).unwrap();
        assert_eq!((s.width,s.height,s.fps,s.bitrate),(1920,1080,60,20000));
    }
}

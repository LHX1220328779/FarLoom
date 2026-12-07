use crate::{check, Result};
use quick_xml::{
    events::{BytesStart, Event},
    Reader,
};
use serde_json::{json, Value};
use std::collections::{BTreeMap, HashSet};
use std::net::{IpAddr, SocketAddr};
use std::str::FromStr;

#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct Endpoint {
    pub ip: IpAddr,
    pub http: u16,
    pub https: u16,
    pub selected: String,
}
impl Endpoint {
    pub fn parse(address: &str) -> Result<Self> {
        check(
            !address.is_empty() && address.len() <= 256 && !address.chars().any(char::is_control),
            "设备地址无效",
        )?;
        let (ip, http) = if let Ok(ip) = IpAddr::from_str(address) {
            (ip, 47989)
        } else if let Ok(socket) = SocketAddr::from_str(address) {
            (socket.ip(), socket.port())
        } else {
            return Err("当前原生认证仅支持已保存的 IPv4/IPv6 地址及端口；域名解析尚未迁移".into());
        };
        check(
            http > 5 && !ip.is_unspecified() && !ip.is_multicast(),
            "设备地址或端口无效",
        )?;
        Ok(Self {
            ip,
            http,
            https: http - 5,
            selected: address.into(),
        })
    }
    pub fn authority(&self, tls: bool) -> String {
        SocketAddr::new(self.ip, if tls { self.https } else { self.http }).to_string()
    }
    pub fn validate_rtsp(&self, text: &str) -> Result<()> {
        let suffix = text
            .strip_prefix("rtspenc://")
            .or_else(|| text.strip_prefix("rtsp://"))
            .ok_or("主机未返回有效 RTSP 地址")?;
        check(
            text.len() <= 2048
                && !suffix.contains(['/', '?', '#', '@'])
                && !text.chars().any(char::is_control),
            "RTSP 地址包含不支持的附加内容",
        )?;
        let socket = SocketAddr::from_str(suffix).map_err(|_| "主机返回的 RTSP 地址或端口无效")?;
        check(
            socket.ip() == self.ip && socket.port() != 0,
            "RTSP 地址与本次已认证设备不一致，未交付启动数据",
        )
    }
}
#[derive(Clone, Debug)]
pub(crate) struct App {
    pub id: i32,
    pub name: String,
    pub hdr: bool,
    pub hidden: bool,
    pub direct: bool,
}
impl App {
    pub fn public(&self) -> Value {
        json!({"id":self.id,"name":self.name,"hdr":self.hdr,"hidden":self.hidden,"direct_launch":self.direct})
    }
}
#[derive(Clone, Debug)]
pub(crate) struct ServerInfo {
    pub uuid: String,
    pub name: String,
    pub app_version: String,
    pub gfe_version: String,
    pub codec: u32,
    pub current: i32,
    pub paired: bool,
    pub https: u16,
}
impl ServerInfo {
    pub fn parse(bytes: &[u8], expected_uuid: Option<&str>) -> Result<Self> {
        let root = document(bytes)?;
        root.success()?;
        let text = |name: &str| root.one(name);
        let uuid = text("uniqueid")?.to_owned();
        check(
            !uuid.is_empty()
                && uuid.len() <= 128
                && uuid
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"-_.:".contains(&c)),
            "主机 UUID 无效",
        )?;
        let paired = match text("PairStatus")? {
            "1" => true,
            "0" => false,
            _ => return Err("主机配对状态无效".into()),
        };
        if let Some(expected) = expected_uuid {
            check(
                uuid.eq_ignore_ascii_case(expected),
                "主机 UUID 与保存身份不一致，未替换信任",
            )?;
            check(paired, "主机未授权此客户端证书；请在被控端检查授权")?;
        }
        let raw_current = text("currentgame")?;
        let parsed_current = parse_i32(raw_current)?;
        let state = text("state")?;
        check(
            state.ends_with("_SERVER_BUSY") || state.ends_with("_SERVER_FREE"),
            "主机会话状态无效",
        )?;
        let current = if state.ends_with("_SERVER_BUSY") {
            check(parsed_current != 0, "忙碌主机未提供当前应用")?;
            parsed_current
        } else {
            0
        };
        let app_version = text("appversion")?.to_owned();
        let parts: Vec<_> = app_version.split('.').collect();
        check(
            parts.len() == 4
                && parts[..3].iter().all(|p| {
                    !p.is_empty()
                        && p.len() <= 8
                        && p.bytes().all(|c| c.is_ascii_digit())
                        && p.parse::<u32>().is_ok()
                })
                && {
                    // Sunshine actually advertises 7.1.431.-1. common-C parses
                    // signed decimal components with strtol; preserve that last component.
                    let tail = parts[3].strip_prefix('-').unwrap_or(parts[3]);
                    !tail.is_empty()
                        && tail.len() <= 8
                        && tail.bytes().all(|c| c.is_ascii_digit())
                        && parts[3].parse::<i32>().is_ok()
                },
            "主机协议版本无效",
        )?;
        check(
            parts[0].parse::<u32>().unwrap() >= 7,
            "此早期主机配对协议尚未迁移",
        )?;
        let https = text("HttpsPort")?
            .parse::<u16>()
            .map_err(|_| "主机 HTTPS 端口无效")?;
        check(https != 0, "主机 HTTPS 端口无效")?;
        let codec = match root.optional("ServerCodecModeSupport")? {
            Some(value) => value.parse::<u32>().map_err(|_| "主机编码能力掩码无效")?,
            None => 1,
        };
        let name = root
            .optional("hostname")?
            .unwrap_or("未命名主机")
            .to_owned();
        check(
            name.len() <= 512 && !name.chars().any(char::is_control),
            "主机名称无效",
        )?;
        let gfe_version = root.optional("GfeVersion")?.unwrap_or("").to_owned();
        check(
            gfe_version.len() <= 64 && !gfe_version.chars().any(char::is_control),
            "主机版本字段无效",
        )?;
        Ok(Self {
            uuid,
            name,
            app_version,
            gfe_version,
            codec,
            current,
            paired,
            https,
        })
    }
    pub fn public(&self, apps: &[App]) -> Value {
        json!({"host_uuid":self.uuid,"name":self.name,"paired":self.paired,
        "tls_pin_verified":true,"state":if self.current==0{"ready"}else{"busy"},"current_app_id":self.current,
        "application_catalog":apps.iter().map(App::public).collect::<Vec<_>>(),"codec_support":self.codec})
    }
}
fn parse_i32(value: &str) -> Result<i32> {
    check(
        !value.is_empty()
            && value
                .bytes()
                .enumerate()
                .all(|(i, c)| c.is_ascii_digit() || (i == 0 && c == b'-')),
        "应用 ID 格式无效",
    )?;
    value
        .parse()
        .map_err(|_| "应用 ID 超出有符号32位范围".into())
}
pub(crate) fn apps(bytes: &[u8]) -> Result<Vec<App>> {
    let root = document(bytes)?;
    root.success()?;
    let mut ids = HashSet::new();
    let mut apps = Vec::new();
    for node in root.children.iter().filter(|n| n.name == "App") {
        let id = parse_i32(node.one("ID")?)?;
        check(
            id != 0 && ids.insert(id) && apps.len() < 2048,
            "应用目录包含无效或重复 ID",
        )?;
        let name = node.one("AppTitle")?.to_owned();
        check(
            name.len() <= 512 && !name.chars().any(char::is_control),
            "应用名称无效",
        )?;
        let hdr = match node.optional("IsHdrSupported")? {
            None | Some("0") => false,
            Some("1") => true,
            _ => return Err("应用 HDR 标记无效".into()),
        };
        apps.push(App {
            id,
            name,
            hdr,
            hidden: false,
            direct: false,
        });
    }
    check(!apps.is_empty(), "主机未返回可连接的应用")?;
    Ok(apps)
}
pub(crate) struct Node {
    pub name: String,
    pub attrs: BTreeMap<String, String>,
    pub text: String,
    pub children: Vec<Node>,
}
impl Node {
    pub fn success(&self) -> Result<()> {
        let status = self.attrs.get("status_code").ok_or("协议响应缺少状态码")?;
        match status.as_str() {
            "200" => Ok(()),
            "401" | "403" => Err("主机拒绝客户端身份或授权".into()),
            "409" => Err("主机会话或配对状态已变化，未接管".into()),
            "408" => Err("主机配对或启动请求超时".into()),
            _ => Err("主机未接受此次协议请求".into()),
        }
    }
    pub fn optional(&self, name: &str) -> Result<Option<&str>> {
        let rows: Vec<_> = self.children.iter().filter(|n| n.name == name).collect();
        check(
            rows.len() <= 1 && rows.iter().all(|n| n.children.is_empty()),
            "协议响应字段重复或嵌套无效",
        )?;
        Ok(rows.first().map(|n| n.text.as_str()))
    }
    pub fn one(&self, name: &str) -> Result<&str> {
        self.optional(name)?
            .ok_or_else(|| "协议响应缺少必需字段".into())
    }
}
fn node(start: &BytesStart<'_>) -> Result<Node> {
    let name = start.name().as_ref().to_owned();
    check(
        name.len() <= 128 && !name.contains(':'),
        "协议 XML 名称无效",
    )?;
    let mut attrs = BTreeMap::new();
    for attribute in start.attributes() {
        let attr = attribute.map_err(|_| "协议 XML 属性重复或无效")?;
        let key = attr.key.as_ref().to_owned();
        let value = quick_xml::escape::unescape(&attr.value)
            .map_err(|_| "协议 XML 属性编码无效")?
            .into_owned();
        check(attrs.insert(key, value).is_none(), "协议 XML 属性重复")?;
    }
    Ok(Node {
        name,
        attrs,
        text: String::new(),
        children: Vec::new(),
    })
}
pub(crate) fn document(bytes: &[u8]) -> Result<Node> {
    check(
        !bytes.is_empty() && bytes.len() <= 512 * 1024,
        "协议响应大小无效",
    )?;
    let text = std::str::from_utf8(bytes).map_err(|_| "协议响应编码无效")?;
    let mut reader = Reader::from_str(text);
    let mut stack = Vec::<Node>::new();
    let mut root = None;
    let mut count = 0;
    loop {
        match reader.read_event().map_err(|_| "协议 XML 无效")? {
            Event::Start(start) => {
                check(
                    stack.len() < 16 && root.is_none(),
                    "协议 XML 嵌套或根元素无效",
                )?;
                stack.push(node(&start)?);
                count += 1;
            }
            Event::Empty(start) => {
                let node = node(&start)?;
                if let Some(parent) = stack.last_mut() {
                    parent.children.push(node);
                } else {
                    check(root.is_none(), "协议 XML 根元素重复")?;
                    root = Some(node);
                }
                count += 1;
            }
            Event::End(_) => {
                let node = stack.pop().ok_or("协议 XML 结束无效")?;
                if let Some(parent) = stack.last_mut() {
                    parent.children.push(node);
                } else {
                    check(root.is_none(), "协议 XML 根元素重复")?;
                    root = Some(node);
                }
            }
            Event::Text(value) => {
                if let Some(parent) = stack.last_mut() {
                    parent.text.push_str(&value);
                } else {
                    check(value.trim().is_empty(), "协议 XML 根外数据无效")?;
                }
            }
            Event::CData(value) => {
                stack
                    .last_mut()
                    .ok_or("协议 XML 文本位置无效")?
                    .text
                    .push_str(&value);
            }
            Event::GeneralRef(reference) => {
                let escaped = format!("&{};", reference.as_ref());
                let value =
                    quick_xml::escape::unescape(&escaped).map_err(|_| "不支持协议 XML 实体")?;
                stack
                    .last_mut()
                    .ok_or("协议 XML 实体位置无效")?
                    .text
                    .push_str(&value);
            }
            Event::Decl(_) => {
                check(stack.is_empty() && root.is_none(), "协议 XML 声明位置无效")?;
            }
            Event::Comment(_) => {}
            Event::Eof => break,
            _ => return Err("不接受协议 DTD、外部实体或处理指令".into()),
        }
        check(count <= 20000, "协议 XML 元素过多")?;
    }
    check(stack.is_empty(), "协议 XML 未完整结束")?;
    let root = root.ok_or("协议 XML 缺少根元素")?;
    check(root.name == "root", "协议 XML 根元素无效")?;
    Ok(root)
}
pub(crate) fn percent(value: &str) -> String {
    let mut result = String::new();
    for b in value.bytes() {
        if b.is_ascii_alphanumeric() || b"-_.~".contains(&b) {
            result.push(b as char);
        } else {
            result.push_str(&format!("%{b:02X}"));
        }
    }
    result
}
pub(crate) fn query(fields: &[(&str, String)]) -> String {
    fields
        .iter()
        .map(|(k, v)| format!("{}={}", percent(k), percent(v)))
        .collect::<Vec<_>>()
        .join("&")
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn strict_server_identity_signed_apps_and_xml_entities() {
        let info=b"<root status_code=\"200\"><uniqueid>host-id</uniqueid><PairStatus>1</PairStatus><state>SUNSHINE_SERVER_BUSY</state><currentgame>-7</currentgame><appversion>7.1.431.-1</appversion><HttpsPort>47984</HttpsPort></root>";
        assert_eq!(
            ServerInfo::parse(info, Some("host-id"))
                .unwrap()
                .app_version,
            "7.1.431.-1"
        );
        for invalid in ["7.1.431.-", "7.1.431.+1", "7.-1.431.0", "7.1.431.-1.0"] {
            let changed = String::from_utf8(info.to_vec())
                .unwrap()
                .replace("7.1.431.-1", invalid);
            assert!(ServerInfo::parse(changed.as_bytes(), Some("host-id")).is_err());
        }
        assert_eq!(
            ServerInfo::parse(info, Some("host-id")).unwrap().current,
            -7
        );
        assert!(ServerInfo::parse(info, Some("other")).is_err());
        let list=apps(b"<root status_code=\"200\"><App><ID>-7</ID><AppTitle>Desk &amp; Work</AppTitle></App></root>").unwrap();
        assert_eq!(list[0].name, "Desk & Work");
        assert!(
            document(b"<!DOCTYPE root SYSTEM 'elsewhere'><root status_code=\"200\"/>").is_err()
        );
        assert!(apps(b"<root status_code=\"200\"><App><ID>1</ID><ID>2</ID><AppTitle>X</AppTitle></App></root>").is_err());
    }
}

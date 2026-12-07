use crate::{crypto, json, system, Result, PACKAGE_LIMIT, PUBLIC_KEY, REPOSITORY};
use serde_json::Value;

#[derive(Clone)]
pub struct Config {
    pub version: String,
    pub channel: String,
}
impl Config {
    pub fn parse(bytes: &[u8]) -> Result<Self> {
        if bytes.len() > 65536 {
            return Err("发行配置过大".into());
        }
        let v = json::object(bytes)?;
        if v["schema"] != 1
            || v["package"] != "farloom"
            || v["architecture"] != "amd64"
            || v["repository"] != REPOSITORY
            || v["runtime_kind"] != "farloom-noqt-v1"
        {
            return Err("此安装未配置可信更新源".into());
        }
        let version = text(&v, "version")?;
        validate_version(&version)?;
        let channel = text(&v, "channel")?;
        if !matches!(channel.as_str(), "development" | "stable") {
            return Err("更新通道不受支持".into());
        }
        Ok(Self { version, channel })
    }
}
#[derive(Clone)]
pub struct Release {
    pub version: String,
    pub tag: String,
    pub url: String,
    pub bytes: u64,
    pub sha256: String,
    pub notes: String,
    pub manifest: Vec<u8>,
    pub signature: Vec<u8>,
}
fn text(v: &Value, key: &str) -> Result<String> {
    v[key]
        .as_str()
        .map(str::to_owned)
        .ok_or_else(|| "更新信息字段无效".into())
}
pub fn validate_version(value: &str) -> Result<()> {
    if value.is_empty()
        || value.len() > 96
        || !value.as_bytes()[0].is_ascii_digit()
        || !value
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b".+:~-".contains(&b))
    {
        return Err("Debian版本格式无效".into());
    }
    Ok(())
}
pub fn tag_valid(tag: &str, channel: &str) -> bool {
    !tag.is_empty()
        && tag.len() <= 128
        && tag
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"._-".contains(&b))
        && (channel != "development"
            || tag
                .strip_prefix("desktop-dev")
                .is_some_and(|v| !v.is_empty() && v.bytes().all(|b| b.is_ascii_digit())))
}
pub fn asset_url(tag: &str, name: &str) -> String {
    format!("https://github.com/{REPOSITORY}/releases/download/{tag}/{name}")
}
pub fn package_asset(version: &str) -> String {
    // GitHub normalizes '~' in uploaded asset names to '.'. Keep the signed
    // Debian version and dpkg ordering unchanged; allow only this exact mapping.
    format!("farloom_{}_amd64.deb",version.replace('~',"."))
}
pub fn parse(bytes: Vec<u8>, signature: Vec<u8>, config: &Config, tag: &str) -> Result<Release> {
    parse_with_key(bytes, signature, config, tag, PUBLIC_KEY)
}
pub(crate) fn parse_with_key(
    bytes: Vec<u8>,
    signature: Vec<u8>,
    config: &Config,
    tag: &str,
    key: &[u8],
) -> Result<Release> {
    if bytes.len() > 65536 || !tag_valid(tag, &config.channel) {
        return Err("发行信息大小或tag无效".into());
    }
    crypto::verify(&bytes, &signature, key)?;
    let v = json::object(&bytes)?;
    if v["schema"] != 1
        || v["package"] != "farloom"
        || v["architecture"] != "amd64"
        || v["channel"] != config.channel
    {
        return Err("签名发行与当前应用或通道不匹配".into());
    }
    let version = text(&v, "version")?;
    validate_version(&version)?;
    let url = text(&v, "url")?;
    let expected = asset_url(tag, &package_asset(&version));
    if url != expected {
        return Err("更新包地址不属于本次GitHub发行".into());
    }
    let length = v["bytes"]
        .as_u64()
        .filter(|n| *n > 0 && *n <= PACKAGE_LIMIT)
        .ok_or("更新包长度无效")?;
    let sha256 = text(&v, "sha256")?;
    if sha256.len() != 64
        || !sha256
            .bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
    {
        return Err("更新包摘要无效".into());
    }
    let notes = text(&v, "notes")?;
    if notes.len() > 8192
        || notes
            .chars()
            .any(|c| c.is_control() && !matches!(c, '\n' | '\r' | '\t'))
    {
        return Err("更新说明无效".into());
    }
    Ok(Release {
        version,
        tag: tag.into(),
        url,
        bytes: length,
        sha256,
        notes,
        manifest: bytes,
        signature,
    })
}
pub fn newer(left: &str, right: &str) -> Result<bool> {
    validate_version(left)?;
    validate_version(right)?;
    let output = system::run(
        "/usr/bin/dpkg",
        &["--compare-versions", left, "gt", right],
        1024,
        std::time::Duration::from_secs(5),
    )?;
    match output.0 {
        0 => Ok(true),
        1 => Ok(false),
        _ => Err("系统无法比较Debian版本".into()),
    }
}
pub(crate) fn tag_from_manifest(bytes: &[u8], config: &Config) -> Result<String> {
    // This is only a bounded hint; parse_with_key verifies every byte afterwards.
    let v = json::object(bytes)?;
    let url = v["url"].as_str().ok_or("更新包来源缺失")?;
    let prefix = format!("https://github.com/{REPOSITORY}/releases/download/");
    let (tag, _) = url
        .strip_prefix(&prefix)
        .and_then(|s| s.split_once('/'))
        .ok_or("更新包来源无效")?;
    if !tag_valid(tag, &config.channel) {
        return Err("发行tag无效".into());
    }
    Ok(tag.into())
}

//! GitHub's public Atom feed is only a tag index. It cannot authorize an update:
//! each candidate still needs the original signed manifest and package checks.
use crate::{manifest, Config, Release, Result, REPOSITORY};
use quick_xml::{events::Event, Reader};
use std::sync::atomic::{AtomicBool, Ordering};

const FEED_LIMIT: u64 = 2 * 1024 * 1024;

fn tags(bytes: &[u8], cancel: &AtomicBool) -> Result<Vec<String>> {
    let text = std::str::from_utf8(bytes).map_err(|_| "备用发行列表编码无效")?;
    let mut reader = Reader::from_str(text);
    reader.config_mut().expand_empty_elements = true;
    let mut stack = Vec::new();
    let mut root_seen = false;
    let mut tags = Vec::new();
    let prefix = format!("https://github.com/{REPOSITORY}/releases/tag/");
    loop {
        if cancel.load(Ordering::Acquire) {
            return Err("已取消更新检查".into());
        }
        match reader.read_event().map_err(|_| "备用发行列表格式无效")? {
            Event::Start(start) => {
                let name = start.name().as_ref().to_owned();
                if stack.is_empty() {
                    if root_seen || name != "feed" {
                        return Err("备用发行列表不是Atom订阅".into());
                    }
                    root_seen = true;
                }
                // Only direct entry/alternate links, never HTML in release notes.
                if stack.len() == 2 && stack[0] == "feed" && stack[1] == "entry" && name == "link" {
                    let mut alternate = false;
                    let mut href = None;
                    for attr in start.attributes() {
                        let attr = attr.map_err(|_| "备用发行链接格式无效")?;
                        let value = quick_xml::escape::unescape(&attr.value)
                            .map_err(|_| "备用发行链接编码无效")?;
                        match attr.key.as_ref() {
                            "rel" => alternate = value == "alternate",
                            "href" => href = Some(value.into_owned()),
                            _ => {}
                        }
                    }
                    if let Some(tag) = href.as_deref().filter(|_| alternate).and_then(|s| s.strip_prefix(&prefix)) {
                        if manifest::tag_valid(tag, "development") && !tags.iter().any(|t| t == tag) {
                            tags.push(tag.to_owned());
                            if tags.len() > 100 {
                                return Err("备用发行列表过大".into());
                            }
                        }
                    }
                }
                stack.push(name);
            }
            Event::End(_) => { stack.pop().ok_or("备用发行列表格式无效")?; }
            Event::Eof => break,
            _ => {}
        }
    }
    if !root_seen || !stack.is_empty() {
        return Err("备用发行列表不完整".into());
    }
    Ok(tags)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn atom_alternate_links_are_only_untrusted_development_tag_hints() {
        let document = br#"<?xml version="1.0"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry><title>notes may mention desktop-dev1</title><link rel="alternate" href="https://github.com/LHX1220328779/FarLoom/releases/tag/desktop-dev415"/><content>ignored</content></entry>
  <entry><link rel="alternate" href="https://github.com/LHX1220328779/FarLoom/releases/tag/desktop-dev415"/></entry>
  <entry><link rel="alternate" href="https://example.invalid/LHX1220328779/FarLoom/releases/tag/desktop-dev999"/></entry>
  <entry><link rel="alternate" href="https://github.com/LHX1220328779/FarLoom/releases/tag/recovery-dev900"/></entry>
  <entry><link rel="replies" href="https://github.com/LHX1220328779/FarLoom/releases/tag/desktop-dev901"/></entry>
</feed>"#;
        assert_eq!(tags(document, &AtomicBool::new(false)).unwrap(), ["desktop-dev415"]);
        assert!(tags(document, &AtomicBool::new(true)).unwrap_err().contains("取消"));
    }
}

pub(crate) fn discover(
    config: &Config,
    cancel: &AtomicBool,
    fetch: &mut impl FnMut(&str, u64, &AtomicBool) -> Result<(u16, Vec<u8>)>,
) -> Result<Option<Release>> {
    if cancel.load(Ordering::Acquire) {
        return Err("已取消更新检查".into());
    }
    let url = format!("https://github.com/{REPOSITORY}/releases.atom");
    let (status, bytes) = fetch(&url, FEED_LIMIT, cancel)?;
    if status != 200 {
        return Err("GitHub检查请求受限，备用发行列表也暂不可用，请稍后重试".into());
    }
    let mut best: Option<Release> = None;
    for tag in tags(&bytes, cancel)? {
        if cancel.load(Ordering::Acquire) {
            return Err("已取消更新检查".into());
        }
        let (mstatus, manifest) = fetch(&manifest::asset_url(&tag, "desktop-update.json"), 65536, cancel)?;
        // Ordinary releases without updater assets can coexist in the feed.
        if mstatus == 404 { continue; }
        if mstatus != 200 {
            return Err("备用发行的签名资产暂不可用，请稍后重试".into());
        }
        let (sstatus, signature) = fetch(&manifest::asset_url(&tag, "desktop-update.json.sig"), 64, cancel)?;
        if sstatus == 404 { continue; }
        if sstatus != 200 {
            return Err("备用发行的签名资产暂不可用，请稍后重试".into());
        }
        let release = manifest::parse(manifest, signature, config, &tag)?;
        if best.as_ref().map(|b| manifest::newer(&release.version, &b.version)).transpose()?.unwrap_or(true) {
            best = Some(release);
        }
    }
    if cancel.load(Ordering::Acquire) {
        return Err("已取消更新检查".into());
    }
    // A feed is a recent, bounded index; absence cannot prove "up to date".
    if let Some(release) = best {
        if manifest::newer(&release.version, &config.version)? {
            return Ok(Some(release));
        }
    }
    Err("GitHub检查请求受限，备用列表中未发现更新版本，请稍后重试".into())
}

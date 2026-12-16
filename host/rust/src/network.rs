use crate::{ensure, profile::valid_output, Result};
use std::ffi::CStr;
use std::net::Ipv4Addr;

#[derive(Clone)]
struct Interface {
    name: String,
    address: Ipv4Addr,
}
fn interfaces() -> Result<Vec<Interface>> {
    struct Guard(*mut libc::ifaddrs);
    impl Drop for Guard {
        fn drop(&mut self) {
            unsafe { libc::freeifaddrs(self.0) }
        }
    }
    let mut first = std::ptr::null_mut();
    ensure(
        unsafe { libc::getifaddrs(&mut first) } == 0,
        "无法读取本机网络接口",
    )?;
    let _guard = Guard(first);
    let mut cursor = first;
    let mut rows = Vec::new();
    while !cursor.is_null() {
        let row = unsafe { &*cursor };
        if row.ifa_flags & libc::IFF_UP as u32 != 0
            && !row.ifa_addr.is_null()
            && unsafe { (*row.ifa_addr).sa_family as i32 } == libc::AF_INET
        {
            let addr = unsafe { &*(row.ifa_addr.cast::<libc::sockaddr_in>()) };
            let address = Ipv4Addr::from(addr.sin_addr.s_addr.to_ne_bytes());
            let name = unsafe { CStr::from_ptr(row.ifa_name) }
                .to_str()
                .map_err(|_| "网络接口名称无效")?
                .into();
            rows.push(Interface { name, address });
        }
        cursor = row.ifa_next;
    }
    Ok(rows)
}
pub(crate) fn is_local(address: Ipv4Addr) -> Result<bool> {
    Ok(
        (address == Ipv4Addr::LOCALHOST || address.is_private() || is_tailnet(address))
            && interfaces()?.iter().any(|row| row.address == address),
    )
}
fn is_tailnet(address: Ipv4Addr) -> bool {
    let b = address.octets();
    b[0] == 100 && (64..=127).contains(&b[1])
}
pub(crate) fn select(network: &str) -> Result<Ipv4Addr> {
    let rows = interfaces()?;
    // A dual-homed host may use Wi-Fi for its default route and a separate
    // private LAN for streaming. An explicit selection must never fall back.
    if let Some(value) = std::env::var_os("FARLOOM_HOST_LAN_IPV4") {
        ensure(network == "lan", "指定局域网地址时请选择局域网模式")?;
        let address = value.to_str().and_then(|s| s.parse::<Ipv4Addr>().ok())
            .filter(Ipv4Addr::is_private).ok_or("请指定有效的私有局域网 IPv4 地址")?;
        ensure(rows.iter().any(|row| row.address == address && row.name != "lo"),
               "指定的局域网 IPv4 地址未在本机启用，未回退其他网络")?;
        return Ok(address);
    }
    if network == "tailnet" {
        // The configured tunnel's actual address is enough; do not run Snap or mutate its daemon.
        let candidates: Vec<_> = rows
            .iter()
            .filter(|r| r.name.starts_with("tailscale") && is_tailnet(r.address))
            .collect();
        ensure(
            candidates.len() == 1,
            "没有唯一的已启用 Tailscale IPv4 接口，未回退其他网络",
        )?;
        return Ok(candidates[0].address);
    }
    ensure(network == "lan", "未知网络类型")?;
    let choices: Vec<_> = rows
        .iter()
        .filter(|r| {
            r.address.is_private()
                && ![
                    "lo",
                    "tailscale",
                    "docker",
                    "veth",
                    "br-",
                    "virbr",
                    "tun",
                    "tap",
                ]
                .iter()
                .any(|p| r.name.starts_with(p))
        })
        .collect();
    ensure(!choices.is_empty(), "尚未连接可用局域网")?;
    let routes = std::fs::read_to_string("/proc/net/route").map_err(|_| "无法核实默认路由")?;
    ensure(routes.len() <= 128 * 1024, "路由信息过大")?;
    for line in routes.lines().skip(1) {
        let fields: Vec<_> = line.split_whitespace().collect();
        if fields.len() >= 8 && fields[1] == "00000000" && fields[7] == "00000000" {
            if let Some(choice) = choices.iter().find(|r| r.name == fields[0]) {
                return Ok(choice.address);
            }
        }
    }
    Ok(choices[0].address)
}

pub(crate) fn outputs(bytes: &[u8]) -> Result<Vec<(String, bool)>> {
    ensure(bytes.len() <= 128 * 1024, "显示器信息过大")?;
    let text = std::str::from_utf8(bytes).map_err(|_| "显示器信息编码无效")?;
    let mut rows = Vec::new();
    for line in text.lines() {
        if line.starts_with(char::is_whitespace) {
            continue;
        }
        let fields: Vec<_> = line.split_whitespace().collect();
        if fields.len() < 3 || fields[1] != "connected" || !valid_output(fields[0]) {
            continue;
        }
        let primary = fields[2] == "primary";
        let Some(mode) = fields.get(if primary { 3 } else { 2 }) else {
            continue;
        };
        let Some((width, rest)) = mode.split_once('x') else {
            continue;
        };
        let height = rest.split(['+', '-']).next().unwrap_or("");
        let dimensions = |s: &str| s.parse::<u32>().is_ok_and(|n| n > 0 && n < 100000);
        if !dimensions(width) || !dimensions(height) || rest == height {
            continue;
        }
        // A disconnected/disabled output has no active geometry and is not a capture candidate.
        ensure(
            !rows.iter().any(|(name, _)| name == fields[0]),
            "显示器身份重复",
        )?;
        rows.push((fields[0].to_owned(), primary));
    }
    Ok(rows)
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn only_active_named_outputs_and_private_networks() {
        assert_eq!(outputs(b"DP-1 connected primary 2560x1440+0+0 (normal)\nHDMI-1 connected (normal)\nDP-2 disconnected\n").unwrap(), vec![("DP-1".into(), true)]);
        assert!(!is_tailnet(Ipv4Addr::new(100, 128, 0, 1)));
        assert!(is_tailnet(Ipv4Addr::new(100, 80, 185, 94)));
    }
}

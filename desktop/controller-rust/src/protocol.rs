//! The existing Sunshine/GameStream protocol, translated from NvHTTP/NvPairingManager.
//! It never issues remote cancel/unpair/quit and never infers resume consent from busy state.
use crate::{
    check,
    crypto::{self, Certificate, Identity, Key, Secret},
    settings::{SavedHost, Settings},
    transport::{Deadline, Transport},
    types::{
        self, BootstrapBinding, ConnectConsent, PairResult, PairingCode, RequestIdentity,
        StreamOptions, ViewerBootstrap, ViewerCaps,
    },
    wire::{self, App, Endpoint, ServerInfo},
    Result,
};
use serde_json::{json, Value};
use std::path::Path;
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc, Mutex,
};
use std::time::{Duration, Instant};

struct Session<'a, T: Transport> {
    transport: &'a mut T,
    identity: &'a Identity,
    endpoint: Endpoint,
    pin: Option<Vec<u8>>,
    cancel: &'a AtomicBool,
    until: Instant,
    account: Option<&'a crate::AccountGrant>,
}
impl<T: Transport> Session<'_, T> {
    fn get(&mut self, path: &str, fields: &[(&str, String)], seconds: u64) -> Result<Vec<u8>> {
        self.get_extra(path, fields, "", seconds)
    }
    fn get_extra(
        &mut self,
        path: &str,
        fields: &[(&str, String)],
        extra: &str,
        seconds: u64,
    ) -> Result<Vec<u8>> {
        if let Some(grant) = self.account { check(grant.current(), "连接授权已失效")?; }
        let mut query = wire::query(&[
            ("uniqueid", self.identity.unique_id.clone()),
            ("uuid", crypto::hex(&crypto::random::<16>()?)),
        ]);
        if !fields.is_empty() {
            query.push('&');
            query.push_str(&wire::query(fields));
        }
        query.push_str(extra);
        let query = Secret(query.into_bytes());
        let deadline = Deadline {
            until: self
                .until
                .min(Instant::now() + Duration::from_secs(seconds))
                .min(self.account.map(|g|g.deadline()).unwrap_or(self.until)),
            cancelled: self.cancel,
            also_cancelled: self.account.map(|g| g.cancelled.as_ref()),
        };
        self.transport.get(
            &self.endpoint,
            self.identity,
            self.pin.as_deref(),
            path,
            std::str::from_utf8(&query.0).map_err(|_| "协议查询编码失败")?,
            &deadline,
        )
    }
    fn verified(&mut self, uuid: &str) -> Result<ServerInfo> {
        check(self.pin.is_some(), "认证查询缺少保存的 TLS pin")?;
        let info = ServerInfo::parse(&self.get("serverinfo", &[], 30)?, Some(uuid))?;
        check(
            info.https == self.endpoint.https,
            "主机 HTTPS 端口与本次固定端点不一致",
        )?;
        Ok(info)
    }
    fn catalog(&mut self, host: Option<&SavedHost>) -> Result<Vec<App>> {
        let mut apps = wire::apps(&self.get("applist", &[], 30)?)?;
        if let Some(host) = host {
            for app in &mut apps {
                if let Some((name, hidden, direct)) = host.prefs.get(&app.id) {
                    if *name == app.name {
                        app.hidden = *hidden;
                        app.direct = *direct;
                    }
                }
            }
        }
        Ok(apps)
    }
    fn pairing(&mut self, fields: &[(&str, String)], timeout: u64) -> Result<wire::Node> {
        let bytes = self.get("pair", fields, timeout)?;
        let result = wire::document(&bytes)?;
        result.success()?;
        check(result.one("paired")? == "1", "主机拒绝配对或批准请求已过期")?;
        Ok(result)
    }
}
pub(crate) struct Inspected {
    pub public: Value,
}
pub(crate) fn inspect<T: Transport>(
    root: &Path,
    record: &Value,
    cancel: &AtomicBool,
    transport: &mut T,
) -> Result<Inspected> {
    let saved = Settings::load(root)?;
    let identity = saved.identity(false)?;
    let (host, endpoint) = saved.select(record)?;
    inspect_identity(&identity, &host, endpoint, cancel, transport, None)
}
fn inspect_identity<T: Transport>(identity: &Identity, host: &SavedHost, endpoint: Endpoint, cancel: &AtomicBool, transport: &mut T, account: Option<&crate::AccountGrant>) -> Result<Inspected> {
    let mut session = Session {
        transport,
        identity: &identity,
        endpoint,
        pin: Some(host.certificate.clone()),
        cancel,
        until: Instant::now() + Duration::from_secs(65),
        account,
    };
    let info = session.verified(&host.uuid)?;
    let apps = session.catalog(Some(&host))?;
    let after = session.verified(&host.uuid)?;
    check(
        after.current == info.current,
        "主机会话在读取目录期间已改变，请刷新",
    )?;
    check(!cancel.load(Ordering::Acquire), "查询已取消")?;
    Ok(Inspected {
        public: after.public(&apps),
    })
}
pub(crate) struct Paired {
    pub result: PairResult,
    pub public: Value,
}
pub(crate) fn pair<T: Transport>(
    root: &Path,
    record: &Value,
    request: &RequestIdentity,
    code: PairingCode,
    cancel: &AtomicBool,
    fence: &Mutex<()>,
    transport: &mut T,
    stage: &mut impl FnMut(&str),
) -> Result<Paired> {
    check(!cancel.load(Ordering::Acquire), "配对已取消")?;
    let saved = Settings::load(root)?;
    let identity = saved.identity(true)?;
    let endpoint = Endpoint::parse(record["address"].as_str().ok_or("设备缺少原生选中地址")?)?;
    saved.check_new(&endpoint, None)?;
    let mut session = Session {
        transport,
        identity: &identity,
        endpoint,
        pin: None,
        cancel,
        until: Instant::now() + Duration::from_secs(100),
        account: None,
    };
    stage("checking_unpaired_host");
    let info = ServerInfo::parse(&session.get("serverinfo", &[], 5)?, None)?;
    check(
        !info.paired && info.current == 0,
        "主机已配对或已有活动会话，未替换身份或接管",
    )?;
    if let Some(expected) = record.get("native_host_uuid").and_then(Value::as_str) {
        check(
            info.uuid.eq_ignore_ascii_case(expected),
            "首次配对的 UUID 与设备记录冲突",
        )?;
    }
    saved.check_new(&session.endpoint, Some(&info.uuid))?;
    session.endpoint.https = info.https;
    let salt = crypto::random::<16>()?;
    let mut derive = Secret(salt.to_vec());
    derive.0.extend_from_slice(code.bytes());
    let digest = Secret(crypto::sha256(&derive.0).to_vec());
    let aes_key = &digest.0[..16];
    stage("waiting_for_host_approval");
    let result = session.pairing(
        &[
            ("devicename", "FarLoom".into()),
            ("updateState", "1".into()),
            ("phrase", "getservercert".into()),
            ("salt", crypto::hex(&salt)),
            ("clientcert", crypto::hex(&identity.certificate)),
        ],
        60,
    )?;
    let server_pem = crypto::unhex(result.one("plaincert")?, 16384)?;
    let server = Certificate::parse(&server_pem)?;
    let client = Certificate::parse(&identity.certificate)?;
    let private_key = Key::parse(&identity.key.0)?;
    let challenge = Secret(crypto::random::<16>()?.to_vec());
    let encrypted = crypto::aes(&challenge.0, aes_key, true)?;
    stage("verifying_pairing_challenge");
    let result = session.pairing(
        &[
            ("devicename", "FarLoom".into()),
            ("updateState", "1".into()),
            ("clientchallenge", crypto::hex(&encrypted.0)),
        ],
        5,
    )?;
    let response = crypto::aes(
        &crypto::unhex(result.one("challengeresponse")?, 64)?,
        aes_key,
        false,
    )?;
    check(response.0.len() == 48, "配对挑战响应长度无效")?;
    let secret = Secret(crypto::random::<16>()?.to_vec());
    let mut proof = Secret(response.0[32..].to_vec());
    proof.0.extend_from_slice(&client.signature()?);
    proof.0.extend_from_slice(&secret.0);
    let proof_hash = Secret(crypto::sha256(&proof.0).to_vec());
    let encrypted = crypto::aes(&proof_hash.0, aes_key, true)?;
    let result = session.pairing(
        &[
            ("devicename", "FarLoom".into()),
            ("updateState", "1".into()),
            ("serverchallengeresp", crypto::hex(&encrypted.0)),
        ],
        5,
    )?;
    let pairing_secret = Secret(crypto::unhex(result.one("pairingsecret")?, 4096)?);
    check(pairing_secret.0.len() > 16, "主机配对签名缺失")?;
    crypto::verify(&server, &pairing_secret.0[..16], &pairing_secret.0[16..])?;
    let mut expected = Secret(challenge.0.clone());
    expected.0.extend_from_slice(&server.signature()?);
    expected.0.extend_from_slice(&pairing_secret.0[..16]);
    check(
        crypto::equal(&crypto::sha256(&expected.0), &response.0[..32]),
        "配对 PIN 不匹配，未保存身份",
    )?;
    let mut client_secret = Secret(secret.0.clone());
    client_secret
        .0
        .extend_from_slice(&crypto::sign(&private_key, &secret.0)?);
    session.pairing(
        &[
            ("devicename", "FarLoom".into()),
            ("updateState", "1".into()),
            ("clientpairingsecret", crypto::hex(&client_secret.0)),
        ],
        5,
    )?;
    // Only after the PIN-bound signed challenge proves the key do we use this candidate leaf for mTLS.
    session.pin = Some(server_pem.clone());
    stage("verifying_paired_host");
    session.pairing(
        &[
            ("devicename", "FarLoom".into()),
            ("updateState", "1".into()),
            ("phrase", "pairchallenge".into()),
        ],
        5,
    )?;
    let verified = session.verified(&info.uuid)?;
    let apps = session.catalog(None)?;
    check(!cancel.load(Ordering::Acquire), "配对已取消，未保存身份")?;
    saved.save_pair(
        &identity,
        &session.endpoint,
        &verified,
        &server_pem,
        &apps,
        cancel,
        fence,
    )?;
    Ok(Paired {
        result: PairResult {
            request: request.clone(),
            address: session.endpoint.selected,
            host_uuid: verified.uuid.clone(),
        },
        public: verified.public(&apps),
    })
}
pub(crate) struct Connected {
    pub files: crate::files::Credentials,
    pub bootstrap: ViewerBootstrap,
    pub public: Value,
}
pub(crate) fn connect<T: Transport>(
    root: &Path,
    record: &Value,
    request: &RequestIdentity,
    consent: &ConnectConsent,
    caps: &Value,
    cancel: Arc<AtomicBool>,
    transport: &mut T,
    stage: &mut impl FnMut(&str),
) -> Result<Connected> {
    request.validate()?;
    consent.validate(request)?;
    let caps = ViewerCaps::parse(caps)?;
    check(!cancel.load(Ordering::Acquire), "会话请求已取消")?;
    let saved = Settings::load(root)?;
    let identity = saved.identity(false)?;
    let (host, endpoint) = saved.select(record)?;
    connect_identity(identity, host, endpoint, saved.sops()?, record, request, consent, caps, cancel, transport, stage, None)
}
fn connect_identity<T: Transport>(identity: Identity, host: SavedHost, endpoint: Endpoint, sops: bool, record: &Value, request: &RequestIdentity, consent: &ConnectConsent, caps: ViewerCaps, cancel: Arc<AtomicBool>, transport: &mut T, stage: &mut impl FnMut(&str), account: Option<&crate::AccountGrant>) -> Result<Connected> {
    let mut session = Session {
        transport,
        identity: &identity,
        endpoint,
        pin: Some(host.certificate.clone()),
        cancel: &cancel,
        until: Instant::now() + Duration::from_secs(155),
        account,
    };
    stage("checking_authenticated_host");
    let first = session.verified(&host.uuid)?;
    let apps = session.catalog(Some(&host))?;
    let (app_id, app_name) = consent.app();
    check(
        apps.iter()
            .any(|app| app.id == app_id && app.name == app_name),
        "应用 ID 已改名、重分配或不可用，未连接",
    )?;
    let mut stream = StreamOptions::from_record(record, first.codec)?;
    // Old viewers have only a software decoder and reject new bootstrap keys.
    // New viewers explicitly advertise their bounded mode selection.
    if caps.decoder_modes.is_empty() {
        check(matches!(stream.decoder.as_str(), "auto" | "software"), "查看器组件尚未迁移所选硬件解码模式")?;
        stream.decoder.clear();
    } else {
        check(caps.decoder_modes.contains(&stream.decoder), "查看器不支持所选解码模式")?;
    }
    let before = session.verified(&host.uuid)?;
    check(
        before.codec == first.codec && before.app_version == first.app_version,
        "主机能力在确认期间已变化，请重新检查",
    )?;
    check(
        before.current == if consent.resume() { app_id } else { 0 },
        if consent.resume() {
            "当前会话已变化，未恢复其他会话"
        } else {
            "主机已有活动会话，需要明确恢复同意"
        },
    )?;
    let key = crypto::random::<16>()?;
    let prefix = crypto::random::<4>()?;
    let mut iv = [0; 16];
    iv[..4].copy_from_slice(&prefix);
    let fields = vec![
        ("appid", app_id.to_string()),
        (
            "mode",
            format!("{}x{}x{}", stream.width, stream.height, stream.fps),
        ),
        ("additionalStates", "1".into()),
        ("sops", if sops { "1" } else { "0" }.into()),
        ("rikey", crypto::hex(&key)),
        ("rikeyid", i32::from_be_bytes(prefix).to_string()),
        (
            "localAudioPlayMode",
            if stream.host_audio { "1" } else { "0" }.into(),
        ),
        ("surroundAudioInfo", "196610".into()),
        ("remoteControllersBitmap", "0".into()),
        ("gcmap", "0".into()),
        ("gcpersist", "0".into()),
    ];
    let verb = if consent.resume() { "resume" } else { "launch" };
    stage(if consent.resume() {
        "resuming"
    } else {
        "launching"
    });
    let response = session.get_extra(
        verb,
        &fields,
        &caps.query,
        if consent.resume() { 30 } else { 120 },
    )?;
    let response = wire::document(&response)?;
    response.success()?;
    check(
        response.one(if consent.resume() {
            "resume"
        } else {
            "gamesession"
        })? == "1",
        "主机未确认创建本次串流",
    )?;
    let url = session.endpoint.routed_rtsp(response.one("sessionUrl0")?)?;
    let after = session.verified(&host.uuid)?;
    check(
        after.current == app_id,
        "启动期间当前应用已改变，未交付查看器；远端应用保持原样",
    )?;
    check(
        after.codec == before.codec && after.app_version == before.app_version,
        "主机能力在启动期间已改变，未交付过期参数",
    )?;
    check(
        !cancel.load(Ordering::Acquire),
        "会话请求已取消，迟到启动结果已丢弃",
    )?;
    let binding = BootstrapBinding {
        request: request.clone(),
        command: if consent.resume() { "resume" } else { "start" }.into(),
        host_uuid: after.uuid.clone(),
        app_id,
        width: stream.width,
        height: stream.height,
        codec: stream.codec.clone(),
    };
    let server = json!({"address":session.endpoint.ip.to_string(),"app_version":after.app_version,"gfe_version":after.gfe_version,
        "rtsp_session_url":url,"codec_support":after.codec});
    let endpoint = session.endpoint.clone();
    drop(session);
    let files = crate::files::Credentials { identity, endpoint, pin: host.certificate, host_uuid: after.uuid.clone() };
    let bootstrap = types::bootstrap(binding, server, &stream, &key, &iv, cancel)?;
    Ok(Connected {
        files,
        bootstrap,
        public: json!({"host":after.public(&apps),"requested":stream.public(),"rendered":false,"phase":"launch_ready"}),
    })
}

fn account_host(grant: &crate::AccountGrant) -> Result<SavedHost> {
    check(grant.current(), "连接授权已失效")?;
    Ok(SavedHost { uuid: grant.uuid.clone(), certificate: grant.pem.clone(), addresses: vec![grant.endpoint.clone()], prefs: Default::default() })
}
pub(crate) fn inspect_account<T: Transport>(grant: &crate::AccountGrant, cancel: &AtomicBool, transport: &mut T) -> Result<Inspected> {
    inspect_identity(&grant.identity(), &account_host(grant)?, grant.endpoint.clone(), cancel, transport, Some(grant))
}
pub(crate) fn connect_account<T: Transport>(grant: &crate::AccountGrant, record: &Value, request: &RequestIdentity, consent: &ConnectConsent, caps: &Value, cancel: Arc<AtomicBool>, transport: &mut T, stage: &mut impl FnMut(&str)) -> Result<Connected> {
    request.validate()?; consent.validate(request)?;
    check(record["address"] == grant.address() && record["native_host_uuid"] == grant.host_uuid(), "授权与连接目标不一致")?;
    connect_identity(grant.identity(), account_host(grant)?, grant.endpoint.clone(), false, record, request, consent, ViewerCaps::parse(caps)?, cancel, transport, stage, Some(grant))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;
    struct Fixture {
        server: Identity,
        pin: [u8; 4],
        client: Vec<u8>,
        key: Vec<u8>,
        server_secret: Vec<u8>,
        challenge: Vec<u8>,
        client_hash: Vec<u8>,
        paired: bool,
        current: i32,
        uuid: String,
        launches: usize,
        raw_launch: String,
        cancel_on_launch: bool,
        https: u16,
    }
    fn xml(body: &str) -> Vec<u8> {
        format!("<root status_code=\"200\">{body}</root>").into_bytes()
    }
    fn fields(query: &str) -> BTreeMap<String, String> {
        query
            .split('&')
            .map(|field| {
                let (k, v) = field.split_once('=').unwrap();
                let mut out = Vec::new();
                let bytes = v.as_bytes();
                let mut i = 0;
                while i < bytes.len() {
                    if bytes[i] == b'%' {
                        out.push(u8::from_str_radix(&v[i + 1..i + 3], 16).unwrap());
                        i += 3;
                    } else {
                        out.push(bytes[i]);
                        i += 1;
                    }
                }
                (k.into(), String::from_utf8(out).unwrap())
            })
            .collect()
    }
    impl Fixture {
        fn new() -> Self {
            Self {
                server: Identity::generate().unwrap(),
                pin: *b"1234",
                client: Vec::new(),
                key: Vec::new(),
                server_secret: Vec::new(),
                challenge: Vec::new(),
                client_hash: Vec::new(),
                paired: false,
                current: 0,
                uuid: "fixture-host".into(),
                launches: 0,
                raw_launch: String::new(),
                cancel_on_launch: false,
                https: 47984,
            }
        }
        fn info(&self) -> Vec<u8> {
            xml(&format!("<uniqueid>{}</uniqueid><hostname>Fixture</hostname><PairStatus>{}</PairStatus><state>SUNSHINE_SERVER_{}</state><currentgame>{}</currentgame><appversion>7.1.431.-1</appversion><HttpsPort>{}</HttpsPort><ServerCodecModeSupport>257</ServerCodecModeSupport>",self.uuid,self.paired as u8,if self.current==0{"FREE"}else{"BUSY"},self.current,self.https))
        }
    }
    impl Transport for Fixture {
        fn get(
            &mut self,
            endpoint: &Endpoint,
            identity: &Identity,
            pin: Option<&[u8]>,
            path: &str,
            query: &str,
            deadline: &Deadline<'_>,
        ) -> Result<Vec<u8>> {
            deadline.check()?;
            let f = fields(query);
            check(
                f["uniqueid"] == identity.unique_id,
                "fixture client id mismatch",
            )?;
            if let Some(pin) = pin {
                check(
                    endpoint.https == self.https,
                    "fixture selected wrong HTTPS port",
                )?;
                check(
                    crypto::leaf(pin)? == crypto::leaf(&self.server.certificate)?,
                    "fixture rejected wrong pin",
                )?;
            }
            match path {
                "serverinfo" => Ok(self.info()),
                "applist" => {
                    check(pin.is_some() && self.paired, "fixture not paired")?;
                    Ok(xml("<App><ID>-7</ID><AppTitle>Desktop</AppTitle><IsHdrSupported>0</IsHdrSupported></App>"))
                }
                "pair" => {
                    if f.get("phrase").map(String::as_str) == Some("getservercert") {
                        self.client = crypto::unhex(&f["clientcert"], 16384)?;
                        let mut seed = crypto::unhex(&f["salt"], 16)?;
                        seed.extend_from_slice(&self.pin);
                        self.key = crypto::sha256(&seed)[..16].to_vec();
                        return Ok(xml(&format!(
                            "<paired>1</paired><plaincert>{}</plaincert>",
                            crypto::hex(&self.server.certificate)
                        )));
                    }
                    if let Some(challenge) = f.get("clientchallenge") {
                        let challenge =
                            crypto::aes(&crypto::unhex(challenge, 16)?, &self.key, false)?;
                        self.server_secret = crypto::random::<16>()?.to_vec();
                        self.challenge = crypto::random::<16>()?.to_vec();
                        let mut data = challenge.0.clone();
                        data.extend_from_slice(
                            &Certificate::parse(&self.server.certificate)?.signature()?,
                        );
                        data.extend_from_slice(&self.server_secret);
                        let mut reply = crypto::sha256(&data).to_vec();
                        reply.extend_from_slice(&self.challenge);
                        let encrypted = crypto::aes(&reply, &self.key, true)?;
                        return Ok(xml(&format!(
                            "<paired>1</paired><challengeresponse>{}</challengeresponse>",
                            crypto::hex(&encrypted.0)
                        )));
                    }
                    if let Some(challenge) = f.get("serverchallengeresp") {
                        self.client_hash =
                            crypto::aes(&crypto::unhex(challenge, 32)?, &self.key, false)?
                                .0
                                .clone();
                        let mut secret = self.server_secret.clone();
                        secret.extend_from_slice(&crypto::sign(
                            &Key::parse(&self.server.key.0)?,
                            &self.server_secret,
                        )?);
                        return Ok(xml(&format!(
                            "<paired>1</paired><pairingsecret>{}</pairingsecret>",
                            crypto::hex(&secret)
                        )));
                    }
                    if let Some(secret) = f.get("clientpairingsecret") {
                        let secret = crypto::unhex(secret, 4096)?;
                        let cert = Certificate::parse(&self.client)?;
                        crypto::verify(&cert, &secret[..16], &secret[16..])?;
                        let mut proof = self.challenge.clone();
                        proof.extend_from_slice(&cert.signature()?);
                        proof.extend_from_slice(&secret[..16]);
                        check(
                            crypto::equal(&crypto::sha256(&proof), &self.client_hash),
                            "fixture client proof mismatch",
                        )?;
                        self.paired = true;
                        return Ok(xml("<paired>1</paired>"));
                    }
                    check(
                        f.get("phrase").map(String::as_str) == Some("pairchallenge")
                            && pin.is_some()
                            && self.paired,
                        "fixture pairing phase invalid",
                    )?;
                    Ok(xml("<paired>1</paired>"))
                }
                "launch" | "resume" => {
                    check(
                        pin.is_some() && self.paired,
                        "fixture launch without authentication",
                    )?;
                    self.launches += 1;
                    self.raw_launch = query.into();
                    self.current = -7;
                    if self.cancel_on_launch {
                        deadline.cancelled.store(true, Ordering::Release);
                    }
                    Ok(xml(&format!(
                        "<{}>1</{}><sessionUrl0>rtspenc://127.0.0.1:48010</sessionUrl0>",
                        if path == "launch" {
                            "gamesession"
                        } else {
                            "resume"
                        },
                        if path == "launch" {
                            "gamesession"
                        } else {
                            "resume"
                        }
                    )))
                }
                _ => Err("unexpected protocol endpoint".into()),
            }
        }
    }
    fn request(n: u64) -> RequestIdentity {
        RequestIdentity {
            request_id: format!("test-{n}"),
            generation: n,
            consent_generation: n,
        }
    }
    fn record() -> Value {
        json!({"name":"Fixture","address":"127.0.0.1","settings":{"width":1920,"height":1080,"fps":60,"bitrate_kbps":18000,"codec":"H.264","decoder":"auto","audio_config":"stereo","audio_on_host":false},"future":"preserve"})
    }
    fn caps() -> Value {
        json!({"protocol":"farloom-native","protocol_version":1,"backend":"farloom-noqt-viewer","viewer_protocol":1,"requires_native_authorized_launch":true,"launch_url_query_parameters":"&corever=1"})
    }
    fn seed(root: &Path, fixture: &mut Fixture) {
        pair(
            root,
            &record(),
            &request(1),
            PairingCode::new("1234").unwrap(),
            &AtomicBool::new(false),
            &Mutex::new(()),
            fixture,
            &mut |_| {},
        )
        .unwrap();
    }
    #[test]
    fn account_inspect_launch_pin_uuid_and_cancellation_use_memory_only() {
        let mut fixture = Fixture::new();
        fixture.uuid = "11223344-5566-7788-99aa-bbccddeeff00".into();
        fixture.paired = true; // Synthetic host has acknowledged the lease.
        let identity = crate::AccountIdentity::generate().unwrap();
        let host = json!({"address":"127.0.0.1","uuid":fixture.uuid,
            "pem":String::from_utf8(fixture.server.certificate.clone()).unwrap()});
        let grant = crate::AccountGrant::new(identity.clone(), &host).unwrap();
        let cancel = Arc::new(AtomicBool::new(false));
        let result = inspect_account(&grant, &cancel, &mut fixture).unwrap();
        assert_eq!(result.public["tls_pin_verified"], true);
        let mut selected = record();selected["native_host_uuid"] = fixture.uuid.clone().into();
        let connected = connect_account(&grant, &selected, &request(1),
            &ConnectConsent::Launch { app_id:-7, app_name:"Desktop".into() },
            &caps(),cancel.clone(),&mut fixture,&mut |_|{}).unwrap();
        assert_eq!(connected.bootstrap.binding().host_uuid,fixture.uuid);
        assert!(fixture.client.is_empty()); // PIN pairing operation never ran.
        assert_eq!(fixture.launches,1);
        grant.revoke();assert!(inspect_account(&grant,&cancel,&mut fixture).is_err());
        let mut changed=host.clone();changed["uuid"]="11223344-5566-7788-99aa-bbccddeeff11".into();
        let wrong_uuid=crate::AccountGrant::new(identity.clone(),&changed).unwrap();
        assert!(inspect_account(&wrong_uuid,&cancel,&mut fixture).is_err());
        changed=host;changed["pem"]=identity.certificate().unwrap().into();
        let wrong_pin=crate::AccountGrant::new(identity,&changed).unwrap();
        assert!(inspect_account(&wrong_pin,&cancel,&mut fixture).is_err());
    }
    #[test]
    fn complete_pair_preserves_identity_then_launch_uses_same_response_key_and_capabilities() {
        let root = crate::settings::temp();
        let mut fixture = Fixture::new();
        fixture.https = 48084;
        seed(&root, &mut fixture);
        let original = Settings::load(&root).unwrap();
        let identity = original.identity(false).unwrap();
        assert_eq!(identity.certificate, fixture.client);
        let snapshot = inspect(&root, &record(), &AtomicBool::new(false), &mut fixture).unwrap();
        assert_eq!(snapshot.public["paired"], true);
        let cancel = Arc::new(AtomicBool::new(false));
        let result = connect(
            &root,
            &record(),
            &request(2),
            &ConnectConsent::Launch {
                app_id: -7,
                app_name: "Desktop".into(),
            },
            &caps(),
            cancel.clone(),
            &mut fixture,
            &mut |_| {},
        )
        .unwrap();
        assert_eq!(result.bootstrap.binding().app_id, -7);
        let mut bytes = Vec::new();
        result.bootstrap.write_to(&mut bytes).unwrap();
        let body: Value = serde_json::from_slice(&bytes).unwrap();
        let launch = fields(&fixture.raw_launch);
        assert!(fixture.raw_launch.ends_with("&corever=1"));
        assert_eq!(launch["surroundAudioInfo"], "196610");
        assert_eq!(launch["mode"], "1920x1080x60");
        assert_eq!(body["stream"]["remote_input_key"], launch["rikey"]);
        assert_eq!(body["stream"]["codec"], "h264");
        assert_eq!(body["server"]["app_version"], "7.1.431.-1");
        assert_eq!(body["stream"]["bitrate_kbps"], 18000);
        let iv = crypto::unhex(body["stream"]["remote_input_iv"].as_str().unwrap(), 16).unwrap();
        assert_eq!(
            i32::from_be_bytes(iv[..4].try_into().unwrap()).to_string(),
            launch["rikeyid"]
        );
        assert!(iv[4..].iter().all(|b| *b == 0));
        assert_eq!(
            Settings::load(&root)
                .unwrap()
                .identity(false)
                .unwrap()
                .certificate,
            identity.certificate
        );
        assert_eq!(result.public["rendered"], false);
        assert!(!result.public.to_string().contains("remote_input"));
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn minimum_resolution_launch_and_bootstrap_agree_and_low_tiers_never_launch() {
        let root=crate::settings::temp();let mut fixture=Fixture::new();seed(&root,&mut fixture);
        for (i,(w,h)) in [(1280,720),(1600,900),(1920,1200)].into_iter().enumerate() {
            let mut r=record();r["settings"]["width"]=w.into();r["settings"]["height"]=h.into();
            let result=connect(&root,&r,&request(i as u64+2),&ConnectConsent::Launch{app_id:-7,app_name:"Desktop".into()},
                &caps(),Arc::new(AtomicBool::new(false)),&mut fixture,&mut |_|{});
            assert!(result.is_err());assert_eq!(fixture.launches,0);
        }
        for (i,(w,h)) in [(1920,1080),(2560,1440),(3840,2160)].into_iter().enumerate() {
            fixture.current=0;
            let mut r=record();r["settings"]["width"]=w.into();r["settings"]["height"]=h.into();
            r["settings"]["fps"]=90.into();r["settings"]["bitrate_kbps"]=18500.into();
            let result=connect(&root,&r,&request(i as u64+10),&ConnectConsent::Launch{app_id:-7,app_name:"Desktop".into()},
                &caps(),Arc::new(AtomicBool::new(false)),&mut fixture,&mut |_|{}).unwrap();
            let mut bytes=Vec::new();result.bootstrap.write_to(&mut bytes).unwrap();
            let bootstrap:Value=serde_json::from_slice(&bytes).unwrap();
            assert_eq!(fields(&fixture.raw_launch)["mode"],format!("{w}x{h}x90"));
            assert_eq!(bootstrap["stream"]["width"],w);assert_eq!(bootstrap["stream"]["height"],h);
            assert_eq!(bootstrap["stream"]["fps"],90);assert_eq!(bootstrap["stream"]["bitrate_kbps"],18500);
        }
        std::fs::remove_dir_all(root).unwrap();
    }
    #[test]
    fn wrong_pin_or_uuid_never_save_or_replace_identity() {
        let root = crate::settings::temp();
        let mut fixture = Fixture::new();
        fixture.pin = *b"9876";
        let error = pair(
            &root,
            &record(),
            &request(1),
            PairingCode::new("1234").unwrap(),
            &AtomicBool::new(false),
            &Mutex::new(()),
            &mut fixture,
            &mut |_| {},
        )
        .err()
        .unwrap();
        assert!(error.contains("PIN"));
        assert!(Settings::load(&root).unwrap().baseline.is_none());
        assert!(!fixture.paired);
        fixture.pin = *b"1234";
        seed(&root, &mut fixture);
        let before = Settings::load(&root).unwrap().baseline;
        fixture.uuid = "replacement".into();
        assert!(inspect(&root, &record(), &AtomicBool::new(false), &mut fixture).is_err());
        assert_eq!(before, Settings::load(&root).unwrap().baseline);
        std::fs::remove_dir_all(root).unwrap();
    }
    #[test]
    fn busy_requires_current_resume_consent_and_late_cancel_drops_bootstrap() {
        let root = crate::settings::temp();
        let mut fixture = Fixture::new();
        seed(&root, &mut fixture);
        fixture.current = -7;
        let cancel = Arc::new(AtomicBool::new(false));
        assert!(connect(
            &root,
            &record(),
            &request(2),
            &ConnectConsent::Launch {
                app_id: -7,
                app_name: "Desktop".into()
            },
            &caps(),
            cancel.clone(),
            &mut fixture,
            &mut |_| {}
        )
        .is_err());
        assert_eq!(fixture.launches, 0);
        assert!(connect(
            &root,
            &record(),
            &request(2),
            &ConnectConsent::Resume {
                app_id: -7,
                app_name: "Desktop".into(),
                confirmed_generation: 1
            },
            &caps(),
            cancel.clone(),
            &mut fixture,
            &mut |_| {}
        )
        .is_err());
        assert_eq!(fixture.launches, 0);
        let result = connect(
            &root,
            &record(),
            &request(3),
            &ConnectConsent::Resume {
                app_id: -7,
                app_name: "Desktop".into(),
                confirmed_generation: 3,
            },
            &caps(),
            cancel.clone(),
            &mut fixture,
            &mut |_| {},
        )
        .unwrap();
        cancel.store(true, Ordering::Release);
        let mut output = Vec::new();
        assert!(result.bootstrap.write_to(&mut output).is_err());
        assert!(output.is_empty());
        fixture.cancel_on_launch = true;
        let cancel = Arc::new(AtomicBool::new(false));
        assert!(connect(
            &root,
            &record(),
            &request(4),
            &ConnectConsent::Resume {
                app_id: -7,
                app_name: "Desktop".into(),
                confirmed_generation: 4
            },
            &caps(),
            cancel,
            &mut fixture,
            &mut |_| {}
        )
        .is_err());
        std::fs::remove_dir_all(root).unwrap();
    }
}

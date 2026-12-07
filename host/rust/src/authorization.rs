use crate::{ensure, tls, Result};
use serde_json::{json, Value};
use std::collections::{HashMap, HashSet};

#[derive(Clone)]
pub(crate) struct Pairing {
    pub id: String,
    pub name: String,
    pub display: String,
    pub leaf: Option<String>,
    pub ambiguous: bool,
}
impl Pairing {
    pub fn public(&self) -> Value {
        json!({"id":self.id, "display_name":self.display, "ambiguous_name":self.ambiguous})
    }
    pub fn same_request(&self, other: &Self) -> bool {
        self.id == other.id
            && self.name == other.name
            && self.leaf == other.leaf
            && !self.ambiguous
            && !other.ambiguous
    }
}
#[derive(Clone)]
pub(crate) struct Client {
    pub uuid: String,
    pub name: String,
    pub source_name: String,
    pub enabled: Option<bool>,
    pub leaf: Option<String>,
    pub distinct: bool,
}
impl Client {
    pub fn public(&self) -> Value {
        let mut value = json!({"uuid":self.uuid, "name":self.name, "canChange":self.can_change()});
        if let Some(enabled) = self.enabled {
            value["enabled"] = enabled.into();
        }
        value
    }
    pub fn can_change(&self) -> bool {
        self.leaf.is_some() && self.enabled.is_some() && self.distinct
    }
    pub fn same_identity(&self, other: &Self) -> bool {
        self.uuid == other.uuid
            && self.source_name == other.source_name
            && self.leaf.is_some()
            && self.leaf == other.leaf
    }
    pub fn matches_access(&self, other: &Self, expected: bool) -> bool {
        self.can_change()
            && other.can_change()
            && self.same_identity(other)
            && other.enabled == Some(expected)
    }
}
fn safe_name(name: &str) -> String {
    let safe: String = name
        .chars()
        .take(128)
        .map(|c| {
            if c.is_alphanumeric() || " ._-/()[]".contains(c) {
                c
            } else {
                ' '
            }
        })
        .collect();
    let safe = safe.split_whitespace().collect::<Vec<_>>().join(" ");
    if safe.is_empty() {
        "未命名设备".into()
    } else {
        safe
    }
}
fn hex(value: &str, n: usize) -> bool {
    value.len() == n && value.bytes().all(|c| c.is_ascii_hexdigit())
}
fn uuid(value: &str) -> bool {
    value.len() == 36
        && value.bytes().enumerate().all(|(i, c)| {
            if [8, 13, 18, 23].contains(&i) {
                c == b'-'
            } else {
                c.is_ascii_hexdigit()
            }
        })
}
pub(crate) fn alias_valid(alias: &str) -> bool {
    alias.is_empty()
        || (alias.len() <= 128
            && alias.chars().count() <= 32
            && !alias.ends_with(' ')
            && alias.chars().next().is_some_and(char::is_alphanumeric)
            && alias
                .chars()
                .all(|c| c.is_alphanumeric() || " ._-".contains(c)))
}
pub(crate) fn pairings(value: &Value) -> Result<Vec<Pairing>> {
    let rows = value["pairings"].as_array().ok_or("待配对列表无效")?;
    ensure(rows.len() <= 256, "待配对列表过大")?;
    let mut ids = HashSet::new();
    let mut names = HashMap::<String, usize>::new();
    let mut result = Vec::new();
    for row in rows {
        let id = row["id"].as_str().ok_or("配对请求身份无效")?;
        let name = row["name"].as_str().ok_or("配对请求名称无效")?;
        ensure(
            hex(id, 32)
                && ids.insert(id.to_ascii_lowercase())
                && !name.is_empty()
                && name.len() <= 128,
            "配对请求身份或名称无效",
        )?;
        let leaf = match row.get("client_leaf") {
            None => None,
            Some(value) => {
                let leaf = value.as_str().ok_or("配对证书身份无效")?;
                ensure(hex(leaf, 64), "配对证书身份无效")?;
                Some(leaf.to_ascii_lowercase())
            }
        };
        let display = safe_name(name);
        *names.entry(display.to_lowercase()).or_default() += 1;
        result.push(Pairing {
            id: id.into(),
            name: name.into(),
            display,
            leaf,
            ambiguous: false,
        });
    }
    for row in &mut result {
        row.ambiguous = names[&row.display.to_lowercase()] != 1;
    }
    Ok(result)
}
pub(crate) fn clients(value: &Value, state: Option<&Value>) -> Result<Vec<Client>> {
    let rows = value["named_certs"].as_array().ok_or("已配对列表无效")?;
    ensure(rows.len() <= 4096, "已配对列表过大")?;
    let mut ids = HashSet::new();
    let mut names = HashMap::<String, usize>::new();
    let mut result = Vec::new();
    for row in rows {
        let id = row["uuid"].as_str().ok_or("已配对设备身份无效")?;
        ensure(
            (uuid(id) || hex(id, 32)) && ids.insert(id.to_ascii_lowercase()),
            "已配对身份无效或重复",
        )?;
        let source_name = row["name"].as_str().unwrap_or("").to_string();
        let name = safe_name(&source_name);
        *names.entry(name.to_lowercase()).or_default() += 1;
        let enabled = if value["status"] == true
            && name == source_name
            && source_name.len() <= 128
            && uuid(id)
        {
            row["enabled"].as_bool()
        } else {
            None
        };
        result.push(Client {
            uuid: id.into(),
            name,
            source_name,
            enabled,
            leaf: None,
            distinct: false,
        });
    }
    for row in &mut result {
        row.distinct = names[&row.name.to_lowercase()] == 1;
    }
    // Listing remains possible for legacy profiles; mutations fail closed without a unique DER binding.
    if let Some(state) = state {
        bind_certificates(&mut result, state);
    }
    Ok(result)
}
fn bind_certificates(rows: &mut [Client], state: &Value) {
    let legacy = &state["root"]["devices"];
    if !(legacy.is_null() || legacy == "" || legacy.as_array().is_some_and(Vec::is_empty)) {
        return;
    }
    let Some(stored) = state["root"]["named_devices"].as_array() else {
        return;
    };
    if stored.len() != rows.len() || rows.len() > 128 {
        return;
    }
    let mut bindings = HashMap::new();
    let mut counts = HashMap::<String, usize>::new();
    for record in stored {
        let (Some(id), Some(name), Some(pem)) = (
            record["uuid"].as_str(),
            record["name"].as_str(),
            record["cert"].as_str(),
        ) else {
            return;
        };
        if bindings.contains_key(id) {
            return;
        }
        let Ok(leaf) = tls::leaf(pem.as_bytes()) else {
            return;
        };
        *counts.entry(leaf.clone()).or_default() += 1;
        bindings.insert(id, (name, leaf));
    }
    if rows
        .iter()
        .any(|row| !bindings.contains_key(row.uuid.as_str()))
    {
        return;
    }
    for row in rows {
        let (name, leaf) = &bindings[row.uuid.as_str()];
        if *name == row.source_name && counts[leaf] == 1 {
            row.leaf = Some(leaf.clone());
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn selection_is_bound_to_name_and_leaf_and_never_auto_approved() {
        let a = "a".repeat(32);
        let b = "b".repeat(32);
        let rows = pairings(&json!({"pairings":[{"id":a,"name":"My PC","client_leaf":"a".repeat(64)}, {"id":b,"name":"my pc","client_leaf":"b".repeat(64)}]})).unwrap();
        assert!(rows.iter().all(|r| r.ambiguous));
        assert!(!rows[0].same_request(&rows[0]));
        let one =
            pairings(&json!({"pairings":[{"id":a,"name":"My PC","client_leaf":"a".repeat(64)}]}))
                .unwrap();
        let changed =
            pairings(&json!({"pairings":[{"id":a,"name":"My PC","client_leaf":"b".repeat(64)}]}))
                .unwrap();
        assert!(!one[0].same_request(&changed[0]));
        assert!(alias_valid("办公电脑"));
        assert!(!alias_valid("bad\nname"));
    }
    #[test]
    fn stale_or_replaced_authorization_is_rejected() {
        let row = Client {
            uuid: "uuid".into(),
            name: "Laptop".into(),
            source_name: "Laptop".into(),
            enabled: Some(true),
            leaf: Some("a".repeat(64)),
            distinct: true,
        };
        assert!(row.matches_access(&row, true));
        let mut changed = row.clone();
        changed.enabled = Some(false);
        assert!(!row.matches_access(&changed, true));
        changed = row.clone();
        changed.leaf = Some("b".repeat(64));
        assert!(!row.same_identity(&changed));
        changed = row.clone();
        changed.source_name = "Other".into();
        assert!(!row.same_identity(&changed));
        changed = row.clone();
        changed.distinct = false;
        assert!(!row.matches_access(&changed, true));
        let legacy = clients(&json!({"status":true,"named_certs":[{"uuid":"01234567-89ab-cdef-0123-456789abcdef","name":"Laptop","enabled":true}]}), None).unwrap();
        assert!(!legacy[0].can_change());
    }
}

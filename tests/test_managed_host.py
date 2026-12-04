import json
import os
from pathlib import Path
import tempfile
import threading
import unittest
from unittest.mock import Mock, patch

from farloom import discovery, host, managed_host


class ManagedIdentityTests(unittest.TestCase):
    def test_fresh_identity_is_private_persistent_and_does_not_replace_manual_identity(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            first = managed_host.identity(root)
            self.assertEqual(managed_host.identity(root), first)
            path = root / "local-identity.json"
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)
            path.chmod(0o644)
            with self.assertRaisesRegex(ValueError, "权限"):
                managed_host.identity(root)
            path.unlink()
            (root / "sunshine").mkdir()
            (root / "sunshine/sunshine_state.json").write_text(
                json.dumps(dict(username="existing-owner", password="existing-hash", salt="existing-salt")))
            with self.assertRaisesRegex(ValueError, "未覆盖"):
                managed_host.identity(root)
            self.assertFalse(path.exists())

    def test_symlinked_identity_does_not_read_or_replace_another_file(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            victim = root / "existing.json"
            victim.write_text("unchanged")
            (root / "local-identity.json").symlink_to(victim)
            with self.assertRaisesRegex(ValueError, "异常"):
                managed_host.identity(root)
            self.assertEqual(victim.read_text(), "unchanged")


class ManagedLifecycleTests(unittest.TestCase):
    def test_selected_tailnet_persists_without_lan_publication_or_fallback(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            manager = managed_host.ManagedHost(root)
            with patch.object(host, "check_desktop"), patch.object(host, "displays", return_value=[("screen", True)]), \
                    patch.object(managed_host.runtime, "binary", return_value="/unused"), \
                    patch.object(host, "tail_address", return_value="100.64.1.2"), \
                    patch.object(manager, "_start_process", return_value=Mock()) as listen, \
                    patch.object(managed_host, "local_interface") as lan, patch.object(discovery, "Advertisement") as publish:
                self.assertEqual(manager.start(network="tailnet"), "100.64.1.2")
                self.assertEqual([entry.args[0] for entry in listen.call_args_list], ["127.0.0.1", "100.64.1.2"])
                manager.close()
                fresh = managed_host.ManagedHost(root)
                self.assertEqual(fresh.preferred_network(), "tailnet")
                with patch.object(host, "tail_address", side_effect=ValueError("没有已连接的 Tailscale")):
                    with self.assertRaisesRegex(ValueError, "Tailscale"):
                        fresh.start()
                lan.assert_not_called()
                publish.assert_not_called()

    def test_stale_pairing_selection_cannot_approve_another_client(self):
        manager = managed_host.ManagedHost()
        manager.proc = Mock()
        manager.proc.poll.return_value = None
        manager.admin = Mock()
        manager.admin.request.return_value = {"pairings": [{"id": "a" * 32, "name": "First"}]}
        with patch.object(host, "submit_pin") as submit:
            with self.assertRaisesRegex(ValueError, "过期"):
                manager.approve("b" * 32, "1234")
            submit.assert_not_called()
            manager.approve("a" * 32, "1234")
            self.assertEqual(submit.call_args.args[1]["id"], "a" * 32)

    def test_cancel_before_worker_starts_never_launches_a_service(self):
        manager = managed_host.ManagedHost()
        manager.cancelled.set()
        with patch.object(managed_host.runtime, "binary") as binary:
            with self.assertRaisesRegex(ValueError, "取消"):
                manager.start()
            binary.assert_not_called()

    def test_cancel_during_bootstrap_releases_owner_lock_and_never_binds_lan(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            manager = managed_host.ManagedHost(root, interface=(2, "192.168.1.20"))
            entered = threading.Event()
            addresses, errors = [], []
            def bootstrap(address):
                addresses.append(address)
                entered.set()
                manager.cancelled.wait(3)
                raise ValueError("已取消准备")
            def start():
                try:
                    manager.start()
                except ValueError as exc:
                    errors.append(str(exc))
            with patch.object(host, "check_desktop"), patch.object(host, "displays", return_value=[("screen", True)]), \
                    patch.object(managed_host.runtime, "binary", return_value="/unused"), \
                    patch.object(manager, "_start_process", side_effect=bootstrap):
                worker = threading.Thread(target=start)
                worker.start()
                self.assertTrue(entered.wait(3))
                manager.close()
                worker.join(3)
            self.assertFalse(worker.is_alive())
            self.assertEqual(addresses, ["127.0.0.1"])
            self.assertEqual(errors, ["已取消准备"])
            self.assertIsNone(manager.lock)
            self.assertIsNone(manager.proc)


class DiscoveryTests(unittest.TestCase):
    def test_only_resolved_default_port_private_ipv4_peers_are_listed(self):
        data = "\n".join((
            "=;eth0;IPv4;FarLoom\\032Desk;_nvstream._tcp;local;desk.local;192.168.1.3;47989;",
            "=;eth0;IPv4;FarLoom\\032Desk;_nvstream._tcp;local;desk.local;192.168.1.3;47989;",
            "=;eth0;IPv4;Other;_nvstream._tcp;local;other.local;8.8.8.8;47989;",
            "=;eth0;IPv4;WrongPort;_nvstream._tcp;local;other.local;192.168.1.4;22;",
            "=;eth0;IPv4;\\232\\191\\156\\229\\178\\154;_nvstream._tcp;local;phone.local;192.168.1.5;47989;",
            "+;eth0;IPv4;Unresolved;_nvstream._tcp;local",
        ))
        with patch.object(discovery.subprocess, "run", return_value=Mock(returncode=0, stdout=data)):
            devices = discovery.nearby()
        self.assertEqual([(d.name, d.address) for d in devices],
                         [("FarLoom Desk", "192.168.1.3"), ("远岚", "192.168.1.5")])

    def test_network_selection_uses_real_private_interface_and_rejects_public_only(self):
        rows = [
            {"ifindex": 4, "ifname": "tailscale0", "addr_info": [{"family": "inet", "scope": "global", "local": "100.64.1.2"}]},
            {"ifindex": 2, "ifname": "eth0", "addr_info": [{"family": "inet", "scope": "global", "local": "192.168.1.20"}]},
        ]
        with patch.object(managed_host.subprocess, "run", side_effect=[
                Mock(stdout=json.dumps(rows)), Mock(stdout='[{"dev":"eth0"}]')]):
            self.assertEqual(managed_host.local_interface(), (2, "192.168.1.20"))
        rows[1]["addr_info"][0]["local"] = "8.8.8.8"
        with patch.object(managed_host.subprocess, "run", return_value=Mock(stdout=json.dumps(rows))):
            with self.assertRaisesRegex(ValueError, "网络"):
                managed_host.local_interface()

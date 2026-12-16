.PHONY: desktop office-trial android-check test verify-package check-source frozen-release-check

desktop:
	bash packaging/build-desktop-source.sh

office-trial:
	bash packaging/office-trial/build-h1.sh

android-check:
	bash android/tests/run.sh

test: check-source
	cd frontend/workbench && npm run build
	cargo test --locked --manifest-path frontend/workbench/src-tauri/Cargo.toml -p farloom-core
	cargo test --locked --manifest-path desktop/controller-rust/Cargo.toml

# This requires an actual unpacked candidate. It is an offline file/dependency check.
verify-package:
	test -n "$(TRIAL)"
	"$(TRIAL)/controller" --check

check-source:
	git diff --check
	bash -n packaging/build-desktop-source.sh packaging/office-trial/build-h1.sh
	python3 -IB -c 'import ast,pathlib; [ast.parse(p.read_text(), filename=str(p)) for p in pathlib.Path("packaging/office-trial").glob("*.py")]'

# Historical dev418 source manifest. Development changes intentionally differ.
frozen-release-check:
	python3 -IB packaging/release/check-source.py

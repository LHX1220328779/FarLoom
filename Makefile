.PHONY: desktop android-check test verify-package check-source

desktop:
	bash packaging/build-desktop-source.sh

android-check:
	bash android/tests/run.sh

# Existing source workflow compatibility: these targets validate source inputs.
test verify-package: check-source

check-source:
	python3 -IB packaging/release/check-source.py

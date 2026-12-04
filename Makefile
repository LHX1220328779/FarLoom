.PHONY: test android-check package verify-package

test:
	/usr/bin/python3 -I -B tests/run.py

android-check:
	bash android/tests/run.sh

package:
	bash packaging/build-deb.sh

verify-package: package
	/usr/bin/python3 -I -B packaging/verify.py --compare dist/farloom_0.1.0-1_all.deb

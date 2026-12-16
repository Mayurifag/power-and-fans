binary := .build/dota-fans
sources := $(wildcard Sources/*.swift)
header := Sources/SMCMessage.h
toolchain = $(patsubst %/usr/bin/swift,%,$(shell xcrun --find swift))
flags := -swift-version 6 -warnings-as-errors -strict-concurrency=complete -import-bridging-header $(header)

.PHONY: build status install uninstall lint

build: $(binary)

$(binary): $(sources) $(header) Makefile
	mkdir -p .build
	swiftc $(flags) -O -whole-module-optimization $(sources) -o $@

status: build
	$(binary) status

install: build
	sudo /bin/sh service.sh install

uninstall:
	sudo /bin/sh service.sh uninstall

.build/swiftformat: repo := nicklockwood/SwiftFormat
.build/swiftformat: release := 0.64.8
.build/swiftformat: asset := swiftformat.zip
.build/swiftformat: digest := 0e72c4bbd35c795723fcb1d9baf672eecac1a9569fed1bd8afc2f79f0c0ce67b
.build/swiftlint: repo := realm/SwiftLint
.build/swiftlint: release := 0.65.1
.build/swiftlint: asset := portable_swiftlint.zip
.build/swiftlint: digest := c1e429b0599cf1b516f369a2d9ec04eaf0e436f3c12b637df8851fa52ff694d0

.build/swiftformat .build/swiftlint: Makefile
	mkdir -p .build
	gh release download $(release) -R $(repo) -p $(asset) -O $@.zip --clobber
	printf '%s  %s\n' $(digest) $@.zip | shasum -a 256 -c -
	unzip -oq $@.zip $(@F) -d .build
	touch $@
	rm $@.zip

lint: .build/swiftformat .build/swiftlint
	swiftc $(flags) -typecheck $(sources)
	xcrun swift-format lint --strict --recursive Sources
	.build/swiftformat --lint --cache ignore Sources
	TOOLCHAIN_DIR="$(toolchain)" .build/swiftlint lint --strict --no-cache Sources
	$$(xcrun --find clang) -isysroot "$$(xcrun --show-sdk-path)" -std=c17 -Weverything -Werror -fsyntax-only -x c $(header)
	shellcheck -s sh service.sh
	shfmt -i 2 -d service.sh
	plutil -lint local.dota-fans.plist
	yamllint .swiftlint.yml .github
	actionlint
	codespell Sources Makefile service.sh local.dota-fans.plist *.md .github

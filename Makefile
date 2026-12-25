binary := .build/dota-fans
sources := $(wildcard macos/Sources/*.c)
headers := $(wildcard macos/Sources/*.h)
warnings := -std=c23 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2 -Werror \
	-Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wundef -Wvla -Wwrite-strings -Wfloat-equal
mac_flags := $(warnings) -D_DARWIN_C_SOURCE -arch arm64 -mcpu=apple-m1
optimize := -O3 -flto -ffp-contract=off -fstack-protector-strong
cppcheck := cppcheck --std=c23 --enable=warning,style,performance,portability --check-level=exhaustive --error-exitcode=1
archive := .build/power-and-fans.tar.gz

.PHONY: build status install uninstall lint linux cppcheck package

build: $(binary)

$(binary): $(sources) $(headers) Makefile
	mkdir -p .build
	clang $(mac_flags) $(optimize) $(sources) -framework IOKit -o $@

linux:
	$(MAKE) -C linux

package:
	mkdir -p .build/linux .build/windows
	x86_64-linux-gnu-gcc $(warnings) $(optimize) -static-pie -s linux/fanctl.c -lm -o .build/linux/fanctl
	x86_64-w64-mingw32-gcc $(warnings) $(optimize) -static -s -Wl,--no-insert-timestamp windows/energy.c \
		-lpowrprof -lwbemuuid -lole32 -loleaut32 -luuid -o .build/windows/energy.exe
	chmod 755 .build/linux/fanctl .build/windows/energy.exe
	install -m 755 linux/install.sh linux/faex9-fans .build/linux/
	install -m 644 linux/faex9-fan-quiet.service .build/linux/
	awk '{ sub(/\r$$/, ""); printf "%s\r\n", $$0 }' windows/energy.cmd > .build/windows/energy.cmd
	chmod 644 .build/windows/energy.cmd
	tar --mtime=@0 --owner=0 --group=0 --numeric-owner -czf $(archive).tmp -C .build \
		linux/install.sh linux/faex9-fans linux/faex9-fan-quiet.service linux/fanctl \
		windows/energy.cmd windows/energy.exe
	tar -tzf $(archive).tmp
	mv $(archive).tmp $(archive)
	sha256sum $(archive)

status: build
	$(binary) status

install: build
	sudo /bin/sh macos/service.sh install

uninstall:
	sudo /bin/sh macos/service.sh uninstall

cppcheck:
	$(cppcheck) --library=posix $(sources) linux/fanctl.c
	$(cppcheck) --platform=win64 windows/energy.c

lint:
	clang $(mac_flags) -fsyntax-only $(sources)
	clang $(mac_flags) --analyze -Xanalyzer -analyzer-werror -Xanalyzer -analyzer-output=text $(sources)
	$$(xcrun --find clang) -isysroot "$$(xcrun --show-sdk-path)" -std=c17 -Weverything -Werror -fsyntax-only -x c $(headers)
	xcrun clang-format --dry-run --Werror $(sources) $(headers) linux/*.c windows/*.c
	shellcheck macos/service.sh linux/install.sh linux/faex9-fans
	shfmt -i 2 -d macos/service.sh linux/install.sh linux/faex9-fans
	plutil -lint macos/local.dota-fans.plist
	yamllint .github
	actionlint
	codespell macos linux windows Makefile *.md .github

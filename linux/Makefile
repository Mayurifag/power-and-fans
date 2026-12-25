warnings := -std=c23 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2 -Werror \
	-Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wundef -Wvla -Wwrite-strings -Wfloat-equal

.PHONY: fanctl lint
fanctl: .build/fanctl

.build/fanctl: fanctl.c Makefile
	mkdir -p .build
	$(CC) $(warnings) -O3 -flto -march=native -ffp-contract=off -fstack-protector-strong $< -lm -o $@

lint:
	$(CC) $(warnings) -O2 -fanalyzer -c fanctl.c -o /dev/null

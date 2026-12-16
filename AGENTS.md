# dota-fans

The daemon sets fan speeds from CPU temperatures while `dota2.app` runs.
This removes the need to switch fan profiles by hand.
It yields to Macs Fan Control and restores automatic control when the game exits.

## Hardware and recovery

- Support only `MacBookPro18,1`. The AppleSMC message layout, ten sensor keys
  and two fans are model-specific.
- Keep the model, sensor, RPM and fan mode checks. Verify writes by reading
  the fan settings back.
- Record recovery state before the first manual write. Clear it only after
  both fans return to automatic mode.
  Never delete a pending recovery marker to force an uninstall.

## Checks and installation

- Use macOS with Xcode 27 or its command line tools, authenticated `gh`,
  actionlint, codespell, ShellCheck, shfmt and yamllint.
  The Makefile downloads SwiftFormat and SwiftLint and verifies their checksums.
- Run `make lint build` locally and in CI. These checks do not access the fans.
- On the supported Mac, `make status` reads the sensors and displays the
  proposed fan speeds.
- Only on request, use `make install` to install and start the root
  LaunchDaemon or `make uninstall` to remove it. Both use `sudo` and can
  change fan settings. Keep `run` and `recover` out of automated checks.

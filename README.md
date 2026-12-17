# Power and fans

Run the commands for your machine from the repository root.

## macOS: `dota2.app` on MacBookPro18,1

The daemon adjusts both fans according to CPU temperature during the game.
It returns control to macOS when the game quits or Macs Fan Control opens.
The sensor keys and fan limits are specific to this Mac model.

Install Xcode 27 or its command line tools.
Check the readings before installing the system daemon:

~~~sh
make status
make install
launchctl print system/local.dota-fans
~~~

`make status` only reads the sensors. `make install` uses sudo and starts the daemon.
Run `make uninstall` to restore automatic control and remove it.
If recovery fails, keep the recovery file in `/private/var/run`.
Resolve the error and retry.

## Linux: FEVM FAEX9

The quiet profile uses the highest CPU, GPU or controller temperature
to set both fan speeds. It requires BIOS 1.04, EC firmware 1.6,
Python 3.10 or later, systemd, debugfs and the `ec_sys` kernel module.
Keep the firmware in control on other models or firmware versions.

~~~sh
bash linux/install.sh
sudo /usr/local/bin/faex9-fanctl status
sudo /usr/local/bin/faex9-fanctl quiet
~~~

The installer uses sudo to install the controller, service and sleep hook.
It restarts the service if it was active or enabled.
`quiet` enables the service at boot and starts it now.
The tool writes to the embedded controller through `ec_sys`.
Stop other fan controllers first.
The service restores firmware control before sleep and resumes
the quiet profile on wake if enabled.

To disable the service and return to firmware control:

~~~sh
sudo /usr/local/bin/faex9-fanctl auto
~~~

## Windows: processor power profiles

`energy` switches between quiet and performance settings for battery
and AC power. It also requests the matching OEM power mode when
PowerShell 7 and `PowerSwitchInterface` are available.
It expects English `powercfg` output and two existing plans:

- Quiet: Balanced (`381b4222-f694-41f0-9685-ff5bb260df2e`)
- Performance: `97a2c2ba-f72a-4d81-a3be-d3b749c4cbc6`

Check the plans before switching. Switching overwrites processor settings
in the selected plan and renames the performance plan to `Energy Perf`.

~~~powershell
powercfg /list
python windows/energy status
python windows/energy quiet
python windows/energy perf
~~~

Omit the argument to toggle profiles. If mise manages Python,
you can use `windows\energy.cmd` instead.

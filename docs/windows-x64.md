# Windows x64 builds

Starting with xGRIB 0.6.2, the only Windows x64 package requires OpenCPN
built with wxWidgets 3.4. The catalogue identifies both wxWidgets 3.3 and
3.4 hosts as `msvc-64`, version `10`, architecture `x86_64`. If your x64
host still uses wxWidgets 3.3, keep xGRIB 0.6.0 until you update OpenCPN.

Install xGRIB from Plugin Manager or use **Options → Plugins → Import plugin**
with the archive ending in `-MSVC-x64.tar.gz`. Disable the bundled GRIB
plugin before enabling xGRIB, then restart OpenCPN.

CircleCI uses OpenCPN 5.15.0 build `5.15.0-0+287.c6e5e11` and wxWidgets
3.4.0. Both API header builds check the installer and SDK hashes in
`ci/windows64-sdk.json`, generate an AMD64 import library from the pinned
host, check the plugin's imports and run plugin and helper tests. The runtime
test imports the archive and checks initialization and shutdown twice.

For the Windows x86 host and Generate troubleshooting, see
[Windows Generate debugging](windows-generate-debugging.md).

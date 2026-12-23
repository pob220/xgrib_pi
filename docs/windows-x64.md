# Windows x64 builds

For the ordinary x86 host, matching release source, RelWithDebInfo builds and
Generate troubleshooting, see [Windows Generate debugging](windows-generate-debugging.md).

xGRIB 0.6.1 adds a Windows x64 build for the OpenCPN 5.15.0 preview
`5.15.0-0+287.c6e5e11` with wxWidgets 3.4.0.

- For wxWidgets 3.4.0, download the xGRIB package ending in
  `-MSVC-x64-wx340.tar.gz`. In OpenCPN, open **Options → Plugins → Import
  plugin** and select the downloaded archive. Disable bundled GRIB before
  enabling xGRIB, then restart OpenCPN.
- For wxWidgets 3.3.4, use the Windows x64 build offered by the catalogue
  for that host.

Both hosts report the same `msvc-64` catalogue target, target version `10`
and architecture `x86_64`. The preview package embeds this metadata for
Plugin Manager import and is distributed separately so automatic catalogue
updates select the build for wxWidgets 3.3.4.

The CircleCI jobs verify the installer and wxWidgets archives against
`ci/windows64-sdk.json` or `ci/windows64-wx340-sdk.json`. Each job generates
an AMD64 import library from the pinned `opencpn.exe`, checks the plugin's
OpenCPN and wxWidgets imports, and runs the plugin and x64 helper tests. It
also imports the packaged tarball into the pinned host, starts OpenCPN and
checks that xGRIB initializes and OpenCPN exits normally, twice.

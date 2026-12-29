# xGRIB for OpenCPN

xGRIB is a catalogue-installable GRIB viewer and environmental-data generator
for OpenCPN. It retains the familiar GRIB timeline, overlays, cursor data,
download tools and plugin-message protocol, while adding an integrated native
generator for combined weather, wave and current GRIB files.

Desktop builds run the shared generator in a separate process. Android runs
that same engine on a background worker behind its native touch interface.
Both paths use the same provider adapters, date-line geometry, UTC handling
and output validation. Generated files open directly in xGRIB.

### 0.6.2 Windows x64

Windows x64 now requires OpenCPN with wxWidgets 3.4. Check the host version
before updating because older x64 hosts share the same catalogue target.
Windows x86 continues to use wxWidgets 3.2. See [Windows x64 builds](docs/windows-x64.md)
for compatibility and installation details.

### 0.6.0 forecast grids and GRIB2 reader

xGRIB now keeps all forecast fields when short runs of zero bytes separate
GRIB2 messages. The fix also applies to gzip and bzip2 files.

When xGRIB recovers complete fields before an unreadable message, select
**Incomplete forecast** to see the warning. xGRIB also checks Gaussian and
Mercator grid definitions and rejects inconsistent complex and CCSDS packing.

Select **Resampled grid** for Gaussian and Mercator conversions or
**Forecast details** for projected grids. xGRIB converts the forecast for
chart display and Weather Routing. Both use the same latitude/longitude
data. The following conversions apply to supported weather fields.

- Gaussian grids use their actual latitude rows. On reduced GRIB1 and GRIB2
  grids, xGRIB reads the number of points on each parallel. Global rows wrap
  at the seam. Regional rows stop where their data ends.
- Mercator grids use their projected row spacing. Alternating scan lines
  are put in geographic order, including on NOAA island forecasts. xGRIB
  recognises the specific Hawaii and Puerto Rico NBM grids whose orientation
  entries conflict with their axis-aligned geometry. Other nonzero Mercator
  orientations remain unsupported.
- Lambert conformal and polar stereographic GRIB2 forecasts can now span
  the dateline. xGRIB rotates grid-relative wind components to east and
  north and leaves cells outside the source footprint undefined. Domains
  containing a projection pole remain unsupported.

Regular GRIB1 and GRIB2 grids, rectangular Gaussian grids and Mercator
grids follow the declared eastward or westward scan across the dateline.
Both chart renderers keep the western column on the western edge.

### 0.5.11 conflict protection

If OpenCPN enables both GRIB plugins, xGRIB warns you and stays inactive
after detecting the conflict. Follow the [switching instructions](#important-installation-rule)
even if Plugin Manager shows both boxes checked.

### New in 0.5.10

World download failures show a short status. If the server supplies an error
message, **Details** opens the complete, selectable text.

### xGRIB 0.5.9 and Weather Routing 1.50.7

On 64-bit hosts with measurable memory, ordinary GRIBs can use more
of the available headroom when their decoded fields and scratch space fit.
Lambert forecasts use the existing regridding and resolution policy.

When **Use read-only GRIB forecasts** is enabled in Weather Routing, its
**Automatic** setting sizes the sharing allowance for the decoded forecast
within available memory. Large forecasts, including ocean passages, can use
the shared read-only path when the system has enough headroom. If the
forecast cannot be shared, Weather Routing uses the timeline service and
reports the memory required and the allowance when size caused the fallback.

### New in 0.5.8

ICON-EU generation uses the new DWD Open Data feed. Native triangular-grid
forecasts are converted to a regular latitude/longitude grid over the
selected area for chart display and routing. If a download is saved but
cannot open, the message identifies the saved file and its size on disk.
Memory refusals also show the forecast load estimate and budget.

### New in 0.5.7

Lambert forecasts keep their preferred grid spacing when it fits the available
forecast memory. If that grid cannot fit, xGRIB tries the next coarser spacing
and reports the selected spacing and the reason in Forecast Details and
compatible Weather Routing reports.

### New in 0.5.6

xGRIB sizes the forecast load budget from available memory, allowing much
larger forecasts on systems with room for them. On constrained systems it
uses the measured headroom or a conservative fallback when it cannot
measure a required limit. If a replacement cannot load, the current
forecast stays open and routes using it can continue.

### New in 0.5.4

xGRIB can interpolate forecasts whose latitude rows are stored in different
orders across forecast times or wind components. Grid values and missing
cells stay at their original coordinates. The corrected grids are used for
chart display and shared with Weather Routing.

On 64-bit systems with available memory, xGRIB can load a replacement
forecast while the open forecast and any routes using it stay available.

### New in 0.5.3

xGRIB reads supported Lambert conformal GRIB2 forecasts, including NOAA HRRR.
It converts the wind to east and north components and resamples the forecast
for chart display and Weather Routing. Forecast details shows the actual
latitude/longitude spacing alongside the source grid spacing. If a new
forecast exceeds the memory available for loading, the current forecast stays
open and any route already using it can continue.

### New in 0.5.1

The Windows generator decodes CCSDS-compressed forecasts such as ECMWF Open
Data. Use **Open Copernicus Marine Data Store** to sign in with CDSE in your
browser, then download a surface-current NetCDF subset with both velocity
components. In **Generate GRIB**, select **Copernicus Marine NetCDF file** and
match its area and UTC times.

### New in 0.5.0

**Download GRIB → World** uses OpenCPN's expanded
[world forecast catalogue](https://github.com/OpenCPN/OpenCPN/commit/750ac70538691ef1c226c3c428228e4aa2e4904c).
It includes ECMWF IFS at 0.1° and 0.25°, AIFS, GFS, ICON, GDPS, ARPEGE,
NOAA RTOFS currents and Copernicus SMOC surface currents. Forecast length
is measured in hours from the model run and capped at the selected model's
limit. **Update Models** refreshes the list.

World downloads use CCSDS compression and open in the viewer. The downloader
reports plain-text server errors and cleans up incomplete transfers. Use
**Generate GRIB** to combine fields from several providers into one file.

### Platform coverage in 0.4.3

The catalogue build suite covers Debian 12/13 (x86_64, ARM64 and ARMHF),
Ubuntu 22.04/24.04 (x86_64 and ARM64), Flatpak 25.08 (x86_64 and ARM64),
Windows x86/x64, macOS Intel/Apple Silicon, and Android ARM64.
Each of the 17 targets builds against both OpenCPN API 1.21 and 1.22.
Catalogue packages retain the API 1.21 baseline.

Linux and macOS checks run the generator tests and deterministic GRIB merge,
then extract and relocate the delivered helper and exercise it with its bundled
runtime data and libraries. ARMHF executes under QEMU; Intel macOS executes
under Rosetta with separate Intel dependencies. These checks do not replace
OpenCPN GUI acceptance tests on the destination devices. The Android build
checks its native runtime and 16 KB page layout; an attached-device test is
separate. Android ARMHF is not currently a qualified package target.

Debian 13 ARMHF builds ecCodes 2.28 from checksum-pinned official sources,
since newer ecCodes releases dropped 32-bit support. Intel macOS uses a pinned
official Homebrew/core snapshot retaining Intel bottles. Ubuntu metadata matches
the host ABI (including Jammy's wx32 suffix); current Ubuntu packages do not
carry the obsolete gtk3 suffix. Publication refuses a missing, duplicate,
mislabelled or stale package, and identifies Intel and ARM Mac uploads separately.
The platform list and expected catalogue identities live in
[`ci/catalogue-platforms.json`](ci/catalogue-platforms.json).

### Fixed in 0.4.2

Failed generation now reports its status and full details in the generator
window and OpenCPN log. It leaves Close available instead of opening a blocking
native error dialog whose long download URLs could put its buttons off-screen.

Hosted-service deployment scripts use the version of the service source for
the image build, API and ingester. Package publication checks the deployed
five-field routing contract, warm same-cycle weather/wave coverage and a small
regional result before uploading. This catches the older four-field deployment
which rejects the gusts required by xGRIB 0.4.x. Updating the desktop client alone
does not upgrade the separately deployed service.

### Improved in 0.4.0

The **Routing** preset includes wind gusts wherever the selected weather
provider publishes them. This applies to both desktop and Android generation,
forecast extension and the matching hosted GFS fallback. AIFS does not supply
gusts. Existing files must be regenerated to gain newly requested fields.

### Improved in 0.3.9

Generate checks the area locally before any other prompts or downloads. Missing,
non-numeric, out-of-range and zero-size coordinates show an immediate message
and select the coordinate to correct. Custom areas do not need a saved preset;
valid date-line crossings remain accepted. Desktop and Android use the same
area rules as the shared generator.

Copernicus sign-in failures distinguish rejected credentials, account actions,
service outages and unsupported sign-in requests where the service supplies a
recognised reason. Errors retain the HTTP status without displaying raw server
responses, passwords or tokens.

### Improved in 0.3.8

Forecast-time checks run locally before downloading, with options when the
selected duration or intervals cannot be supplied. Weather, waves and currents
retain their independent native intervals. Sources without a usable common
UTC period require a decision; valid partial coverage produces a completion
note and keeps all records. Changing settings is the default choice, so a
forecast is never shortened or a source omitted without an explicit selection.

Extended forecasts assess preferred and fallback sources together. Equivalent
Met Office and GFS mean sea-level pressure fields share one coverage timeline,
preventing an unnecessary restriction to the shorter forecast. These checks
use the shared generator on desktop and Android and retain the improved
dateline and UTC handling described below.

### Improved in 0.3.7

Date-line downloads and generation use a consistent eastward interpretation
across supported providers. Enter west greater than east, for example
**W=170, E=-170**, to select the 20-degree Pacific strip. The chart-area selector, saved areas and size estimates use the
same eastward interpretation. Output fields have continuous longitude columns
and can be sampled on either side of 180 degrees.

This applies to every viable combination of GFS (including hosted failover),
ECMWF IFS/AIFS, GFS/Copernicus global waves, Copernicus global currents, TPXO,
XTD and suitable imported GRIB/NetCDF data. Providers retain their native grids,
fields and forecast cadence. Imported regular latitude/longitude fragments are
stitched by field, level, cycle and valid time before combination; gaps and
conflicting seam values fail explicitly. Timeline interpolation also handles
longitude-convention and resolution changes at forecast handovers.

Forecast timestamps stay in UTC across the date line: different local
calendar dates never add or subtract a day from a field. NetCDF origins with
positive or negative UTC offsets are normalized before selection; unsupported
noncivil calendars fail explicitly. Midnight, year-end and leap-day tests
verify GRIB1 currents and GRIB2 weather/waves retain the same valid times.
If weather/current coverage does not overlap, the shared merge error shows
both UTC ranges and explains how to change duration or current start time.
Global ARCO readers support both padded and clipped boundary chunks so that
Copernicus currents and waves retain western cells next to the longitude seam.

Regional sources still require genuine geographical coverage: a Pacific box
cannot be supplied by UKV, Nordic, ICON-EU, the exposed HRRR/RTOFS regions or
European coastal-current products. Selecting an uncovered source produces a
coverage error. Hosted GFS failover retains the cache's existing field support.

### New in 0.3.6

GFS weather and waves automatically switch from NOAA NOMADS to the hosted
regional service at `https://grib.agentracert.com` when NOAA cannot be reached,
returns a rate-limit response, or has a service outage. Successful timesteps
are retained; the service supplies only the remainder at the same forecast
cycle and native 0.25-degree grid. The client verifies the result checksum,
field levels, times and geographical coverage before merging it.

Failover requires no account or access-key setup. It sends the selected area
to the hosted service, which reads its scheduled NOAA/AWS cache. The current
cache supports **minimal/routing GFS weather and GFS waves**. Marine/all weather
presets still require additional cached fields; xGRIB reports that limitation
and never removes requested fields. Ordinary missing forecast files retain
the existing cycle-selection behaviour. Other providers are unchanged.

### Fixed in 0.3.5

Opening the Android weather panel no longer queries an empty wxQt button
bitmap. Action buttons measure the source icon, preserving their translated
labels and avoiding the startup crash. Forecast generator source menus now
use the same touch-sized rows as the UTC time picker and support touch scrolling.
Android shutdown also finishes deferred Qt widget destruction before a plugin
replacement unloads the library.

### New in 0.3

OpenCPN now receives xGRIB's complete semantic version through plugin API 1.17
instead of displaying only the major and minor components. The global and
wrapped-grid regression fixtures also build with the older ecCodes API supplied
by Ubuntu 22.04.

### Added in 0.2.6

Global ECMWF IFS/AIFS weather can now be combined with regional currents near
Tonga and elsewhere across the longitude seam. The shared GRIB coverage check
uses the grid width and scanning direction, so global fields and regional
fields crossing 180 degrees retain their true coverage. This also applies to
other providers and imported regular latitude/longitude GRIBs, with or without
waves. Truly disjoint weather/current areas are still rejected.

### Added in 0.2.5.2

The generator shows automatically refreshed GRIB file and decoded-data size
estimates where supported, then measured totals after generation. Estimates
are planning guides, not total application RAM or memory limits; uncertain
components are labelled explicitly. A small `.size-report.json` beside each
GUI-generated GRIB supports estimate comparisons without storing credentials.
It does include the requested area/time, so review it before sharing.
See [size-estimate coverage and reporting](generator/docs/estimates.md).

The environmental generator can optionally extend a manually selected
short-range forecast to 15 days. Preferred weather, wave and current records
retain priority over explicitly selected long-range sources; xGRIB writes one
composite GRIB with each provider's native cadence. For example, UKV remains
hourly through 54 hours and three-hourly through 120 hours before NOAA GFS
continues the weather timeline. The generator reports the actual component
coverage after completion. Forecast duration is measured from the requested
UTC start; model-cycle age is allowed for and the final file is capped at the
requested end so weather, waves and currents cannot silently leave a
current-only tail.

### Android in 0.2.5.5

The `android-arm64` CircleCI job builds against OpenCPN 5.14 and retains an
`-import.tar.gz` archive for Android's plugin manager. Run
`bash ci/build-android-arm64.sh` locally with an Android NDK to produce the
same artifacts in `artifacts/android-arm64/package/`.

The Android build includes the GRIB viewer, local-file opening, the native
download settings screen and a touch-sized **Generate GRIB** workflow. Its
**On-tablet forecast** tab downloads NOAA GFS weather and GFS Wave for a
selected area and time span. RTOFS ocean currents can be added for one of
NOAA's published GRIB regions. The generated forecast begins at the next
three-hour UTC step; the plugin chooses a published model cycle, downloads
each component, checks the GRIB stream and keeps only current vectors within
the selected forecast window. It pauses between NOAA GRIB Filter requests in
line with [NOAA's service guidance](https://nomads.ncep.noaa.gov/info.php?page=gribfilter), so a longer forecast can take several
minutes. Forecasts are saved in xGRIB's `generated`
folder and opened immediately. **Combine local files** still merges up to
three complete, uncompressed GRIB files already on the tablet.

RTOFS GRIB currents are regional: NOAA's published regions do not cover every
route, including the UK coastal waters. Select a current region that covers
the intended route and tap **Use area** for an editable starting area. The
dialog checks the area against the selected region before downloading. Outside
these regions, use weather and waves without
currents or combine a suitable local current GRIB. The Android provider tab
does not yet expose the desktop generator's other weather, wave and current
providers. Android downloads use OpenCPN's foreground download API because
its background completion callback did not advance reliably in the tested
OpenCPN 5.14 Android build.

On a Galaxy Tab A9+ with Android 15, xGRIB opened a GRIB2 file and supplied
seven forecast frames to a completed Weather Routing 1.17.12 route. The
Android generator combined two selected local files into a 294-message GRIB2
stream and opened it in xGRIB. It also downloaded a live 24-hour GFS weather
and wave forecast (54 messages) and a six-hour forecast with RTOFS Gulf of
Alaska currents. The latter opened in xGRIB with 32 messages: three weather
and wave steps plus seven hourly ocean-current U/V pairs. The stock OpenCPN
5.14 Android file
chooser returns an empty filename to plugins; these tests used the fix on the
`fix/android-5.14-plugin-support` core branch.

## Important installation rule

Use only one GRIB viewer at a time. To switch to xGRIB, follow these steps.

1. Close the bundled GRIB viewer. On Android, if you have used GRIB, fully
   exit and reopen OpenCPN before changing plugins. Leave the GRIB viewer closed.
2. In **Settings > Plugins**, disable **GRIB**, enable **xGRIB** and press **OK**.
3. **Fully exit and restart OpenCPN** before opening xGRIB. Switching the
   checkbox off and on does not clear a detected conflict.

## Supported generator sources

- Weather: NOAA GFS and HRRR, Met Office UKV, MET Norway Nordic, DWD ICON-EU,
  ECMWF IFS/AIFS Open Data, or an existing GRIB. The provider-aware **All
  available display data** preset includes supported surface, convective and
  pressure-level fields.
- Waves: NOAA GFS Wave and Copernicus Marine Global Waves.
- Currents: Offline current from a separately supplied xGRIB `.xtd` package,
  Marine.ie Irish Sea, NOAA RTOFS, Copernicus NWS/Global, an existing GRIB,
  NetCDF, or synthetic test data.
- Optional local tidal source: TPXO10 direct model/cache. This produces
  astronomical tidal currents only and requires the user to supply their own
  TPXO Atlas data.

Some sources require provider credentials or separately licensed local model
data. These are not bundled with xGRIB.

### Offline current (.xtd)

**Offline current** uses a separately supplied `.xtd` package containing
curated global current information. It provides astronomical tidal streams and,
with XTD v2 data, an optional expected seasonal global-current overlay. Select
the package in the generator's current-source controls; xGRIB authenticates it
and shows its model, coverage, resolution, constituent count, and build
identity before generation is enabled. The selected path is retained in the
plugin settings.

The astronomical component of the global XTD data is derived from a range of
publicly available sources and normalized into a runtime-optimized
representation of eastward and northward tidal-current harmonics. Package
metadata records its source collection, attribution, build version and
prediction conventions. This component does not contain or predict ocean
circulation, Gulf Stream or gyre flow, storm surge, wind-driven residuals,
river flow, or other non-tidal currents. Use a forecast/model provider when
those effects are required.

Offline current does not require internet access or original source datasets
at runtime. It is separate from the direct local-model and prepared-cache
options, which use model data supplied locally by the user. The global XTD
package is deliberately not embedded in the plugin archive because of its size
and update lifecycle. Distribution requires compliance with every source
dataset's licence, attribution and redistribution terms. The reader and
package format do not themselves grant permission to redistribute model data.
See [the XTD v1 reader format](docs/xtd-format-v1.md).

An XTD v2 package can additionally contain long-term mean and predictable
seasonal circulation. When such a package is selected, choose explicitly
between **Astronomical tide only** and **Tide + expected seasonal
circulation**. The latter is historical climatology, not an ocean-current
forecast. Existing XTD v1 settings remain tide-only and no mode falls back
silently. See [the XTD v2 container format](docs/xtd-format-v2.md).

For diagnostics and independent validation, the bundled native helper can
sample a package without generating a GRIB:

```sh
environmental-grib sample-xtd currents.xtd \
  --latitude 53.75 --longitude -5.2 \
  --time 2026-07-13T12:00:00Z --mode tide-expected-seasonal
```

The reported direction is the oceanographic direction **towards** which the
current flows. Regional sampling reads only the necessary tide/residual tiles;
uncertainty tiles are not loaded for ordinary prediction.

## Build

The xGRIB viewer requires the normal OpenCPN plugin toolchain plus development
packages for wxWidgets, bzip2 and zlib. A pinned Jasper 4.2.9 is built
statically by default. Building the bundled native
generator also requires ecCodes, NetCDF, libcurl, jsoncpp, Qhull, Blosc,
libzip, PROJ, libsodium and Zstandard.

```sh
git clone --recurse-submodules https://github.com/pob220/xgrib_pi.git
cd xgrib_pi
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DBUNDLE_GENERATOR_RUNTIME=ON
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

Named presets make the tested platform intent explicit:

```sh
cmake --preset linux-release
cmake --build --preset linux-release-build
ctest --preset linux-release-test
```

For an optimized build with debugging symbols, use the corresponding
`linux-relwithdebinfo`, `macos-arm64-relwithdebinfo` or
`windows-plugin-x86-relwithdebinfo` preset and its `-build` / `-test` presets.
Windows retains the staged x64 helper specified by `XGRIB_GENERATOR_STAGE`;
debugging the helper itself requires building that helper with symbols too.

A development launcher can set `XGRIB_PLUGIN_DATA_DIR` to its installed
`share/opencpn/plugins/xgrib_pi` directory to keep resources and the helper
paired with its plugin library despite an older per-user installation.

Before pushing shared source, CMake, dependency, metadata or packaging changes,
run the clean end-to-end local preflight:

```sh
scripts/validate-before-push.sh
```

It checks the recorded submodules and portable gettext paths, configures from a
clean directory, builds, runs CTest, performs the deterministic merge and
production-reader reopen, stages the helper, packages xGRIB and validates the
unique archive/metadata pair. On Windows use
`ci\validate-before-push-windows.ps1`; `-ChecksOnly` performs just the fast
syntax, repository and preset checks.

Linux catalogue packages include a private helper runtime and ecCodes/PROJ
data. They do not alter OpenCPN's process-wide library search path.

See [the architecture note](docs/architecture.md) and
[catalogue release procedure](docs/catalogue-release.md). The repeatable local,
container, hosted-platform and evidence workflow is documented in
[Alpha validation](docs/alpha-validation.md). Provider formats, field coverage
and conversion details are listed in [Weather providers and display-data
presets](docs/weather-providers.md).

Generated model data is for planning and experimentation. It is not an
official navigation product and does not replace notices to mariners,
observations, forecasts, or prudent seamanship.

## License

xGRIB is GPL-3.0-or-later. The native helper is MIT licensed. Bundled
third-party components retain their respective licenses.

## Package hosting

Open-source package repository hosting is graciously provided by
[Cloudsmith](https://cloudsmith.com/).

# Update xGRIB to 0.6.0

This release combines the GRIB2 reader fixes developed for 0.5.12 with
expanded forecast grid support. Charts, cursor readings and compatible
versions of Weather Routing use the same converted fields.

## Reader fixes from 0.5.12

- Read successive GRIB2 messages separated by short runs of zero bytes,
  including in gzip and bzip2 files.
- Keep complete fields before a truncated message and show an
  **Incomplete forecast** warning.
- Check grid definitions, bitmap reuse, complex packing and CCSDS data
  before displaying a field.
- Use the actual latitudes of Gaussian and Mercator rows when converting
  to regular latitude/longitude. Preserve missing data and interpolate
  directions across north.
- Respect eastward and westward scans across the dateline in both chart
  renderers and at equivalent longitudes in weather queries.

## Extended grid support in 0.6.0

- Read supported full and regional reduced Gaussian GRIB1 and GRIB2
  fields. Use the point count on each parallel and keep missing edges
  outside the area supplied.
- Correct alternating scan lines on NOAA Mercator forecasts, including
  Guam, Hawaii and Puerto Rico. Handle the verified NBM orientation
  conventions on Hawaii and Puerto Rico grids.
- Display Lambert conformal GRIB2 forecasts spanning the dateline and
  polar stereographic GRIB2 forecasts such as HRRR Alaska. Rotate
  grid-relative wind vectors into east and north components and mask areas
  outside the forecast.
- Keep interval maxima and minima separate from instantaneous temperature.

The new support covers known grid geometries and supported weather
parameters. Arbitrary rotated Mercator grids and projected domains
containing a pole remain unsupported.

## Desktop validation

Checked the packaged Linux build in isolated OpenCPN profiles against 914
GRIB2 cases, including deliberately corrupt files. Compared weather values,
coordinates and coverage with ecCodes and PROJ. Checked dateline overlays
with software and OpenGL rendering. Weather Routing 1.52.3 completed four
wind scenarios in both read-only and timeline modes with identical route
points and arrival times. Three used NOAA forecasts. The fourth used a
controlled wind field on an ECMWF reduced Gaussian grid.

Disable the bundled GRIB plugin before enabling xGRIB and restart OpenCPN.

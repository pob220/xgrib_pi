#include "XgribPluginPolicy.h"

#include <array>

#include <wx/config.h>
#include <wx/string.h>
#include <wx/utils.h>

bool IsBundledGribPluginEnabled(wxConfigBase* config) {
  if (!config) return false;

  static const std::array<wxString, 3> pluginGroups = {
      "/PlugIns/libgrib_pi.so", "/PlugIns/libgrib_pi.dylib",
      "/PlugIns/grib_pi.dll"};

  const wxString originalPath = config->GetPath();
  bool enabled = false;
  for (const wxString& group : pluginGroups) {
    if (!config->HasGroup(group)) continue;
    config->SetPath(group);
    if (config->ReadBool("bEnabled", false)) {
      enabled = true;
      break;
    }
  }
  config->SetPath(originalPath);
  return enabled;
}

namespace {
// A library static disappears on unload. Keep this flag process-local, never
// write it into opencpn.conf, and ignore values inherited by child processes.
constexpr char kRestartMarker[] = "XGRIB_CONFLICT_PID";
}

bool GribRestartRequired() {
  wxString value;
  return wxGetEnv(kRestartMarker, &value) &&
         value == wxString::Format("%lu", wxGetProcessId());
}

void RequireGribRestart() {
  wxSetEnv(kRestartMarker, wxString::Format("%lu", wxGetProcessId()));
}

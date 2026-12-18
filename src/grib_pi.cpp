/***************************************************************************
 *   Copyright (C) 2010 by David S. Register                               *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor, Boston, MA 02110-1301,  USA.         *
 ***************************************************************************/
/**
 * \file
 * \implements \ref grib_pi.h
 */
#include "wx/wxprec.h"

#ifndef WX_PRECOMP
#include "wx/wx.h"

#include "pi_gl.h"

#ifdef ocpnUSE_GL
#include <wx/glcanvas.h>
#endif
#endif  // precompiled headers

#include <wx/fileconf.h>
#include <wx/stdpaths.h>
#ifdef __OCPN__ANDROID__
#include <wx/imagpng.h>
#endif

#include <algorithm>
#include <limits>
#include <new>
#include "ReadOnlyGribForecast.h"
#include <jasper/jasper.h>

#include "GribProtocolVersion.h"
#include "GribOpenRequest.h"
#include <array>
#include <algorithm>
#include "SystemMemory.h"
#include "grib_pi.h"

#ifdef __WXQT__
#include "qdebug.h"
#endif

#ifdef __OCPN__ANDROID__
#include <QCoreApplication>
#include <QEvent>
#endif

double g_ContentScaleFactor;

// the class factories, used to create and destroy instances of the PlugIn

extern "C" DECL_EXP opencpn_plugin* create_pi(void* ppimgr) {
  return new grib_pi(ppimgr);
}

extern "C" DECL_EXP void destroy_pi(opencpn_plugin* p) { delete p; }

extern int m_DialogStyle;

grib_pi* g_pi;
bool g_bpause;

//---------------------------------------------------------------------------------------------------------
//
//    Grib PlugIn Implementation
//
//---------------------------------------------------------------------------------------------------------

#include "icons.h"
#include "XgribPaths.h"
#include "WorldGribModels.h"
#include "XgribPluginPolicy.h"

//---------------------------------------------------------------------------------------------------------
//
//          PlugIn initialization and de-init
//
//---------------------------------------------------------------------------------------------------------

grib_pi::grib_pi(void* ppimgr) : opencpn_plugin_117(ppimgr) {
#ifdef __OCPN__ANDROID__
  // Android plugins link a private static wxQt. Its image-handler registry
  // is separate from the host's, including after a disable/reload cycle.
  if (!wxImage::FindHandler(wxBITMAP_TYPE_PNG))
    wxImage::AddHandler(new wxPNGHandler);
#endif
  // Create the PlugIn icons
  initialize_images();

  const wxString shareLocn = GetXgribDataDirectory();
#ifdef __OCPN__ANDROID__
  // OpenCPN 5.14 keeps a virtual GetSubBitmap() result after unloading
  // disabled plugins. Construct the bitmap directly in the host so the
  // copy's wxBitmapRefData never points back into our private wxQt.
  // Passing the result through make_unique would copy it inside xGRIB.
  const wxString panelPath = shareLocn + "grib-android.svg";
  if (wxFileExists(panelPath))
    m_panelBitmap.reset(new wxBitmap(GetBitmapFromSVGFile(panelPath, 32, 32)));
#else
  wxImage panelIcon(shareLocn + "grib_panel_icon.png");
  if (panelIcon.IsOk())
    m_panelBitmap = wxBitmap(panelIcon);
  else
    wxLogMessage("    GRIB panel icon NOT loaded");
#endif

  m_pLastTimelineSet = nullptr;
  m_leftclick_tool_id = -1;
  m_bShowGrib = false;
  m_bZoomToCenterAtInit = false;
  m_bZoomToCenterAtInitExplicit = false;
  m_GUIScaleFactor = -1.;
  m_boat_lat = std::numeric_limits<double>::quiet_NaN();
  m_boat_lon = std::numeric_limits<double>::quiet_NaN();
  m_boat_cog = std::numeric_limits<double>::quiet_NaN();
  m_boat_sog = std::numeric_limits<double>::quiet_NaN();
  m_boat_time = 0;
  g_pi = this;
}

grib_pi::~grib_pi(void) {
  delete _img_grib_pi;
  delete _img_grib;
  delete m_pLastTimelineSet;
}

int grib_pi::Init(void) {
  // At startup the host canvas may not exist yet. In that case request
  // only LateInit to show the warning. The host will call DeInit either way.
  m_pconfig = GetOCPNConfigObject();
  m_bBundledGribConflict = GribRestartRequired() ||
                          IsBundledGribPluginEnabled(m_pconfig);
  if (m_bBundledGribConflict) {
    if (!GetOCPNCanvasWindow()) return WANTS_LATE_INIT;
    WarnGribConflict();
    return 0;
  }

  // JasPer 4.x requires library and calling-thread initialization before
  // decoding GRIB2 JPEG fields. GRIBFile decoding occurs on the UI thread.
#if defined(JAS_VERSION_MAJOR) && JAS_VERSION_MAJOR >= 2
  jas_conf_clear();
  jas_conf_set_max_mem_usage(256u * 1024u * 1024u);
  if (jas_init_library() != 0) {
    wxLogError("xGRIB: unable to initialize the JPEG2000 decoder");
    return 0;
  }
  if (jas_init_thread() != 0) {
    jas_cleanup_library();
    wxLogError("xGRIB: unable to initialize the JPEG2000 decoder thread");
    return 0;
  }
#else
  if (jas_init() != 0) {
    wxLogError("xGRIB: unable to initialize the JPEG2000 decoder");
    return 0;
  }
#endif
  m_jasperInitialized = true;

  AddLocaleCatalog("opencpn-xgrib_pi");

  // Set some default private member parameters
  m_CtrlBarxy = wxPoint(0, 0);
  m_CursorDataxy = wxPoint(0, 0);

  ::wxDisplaySize(&m_display_width, &m_display_height);
  m_DialogStyleChanged = false;

  //    And load the configuration items
  LoadConfig();

  // Get a pointer to the opencpn display canvas, to use as a parent for the
  // GRIB dialog
  m_parent_window = GetOCPNCanvasWindow();

  g_ContentScaleFactor = m_parent_window->GetContentScaleFactor();

  //      int m_height = GetChartbarHeight();
  //    This PlugIn needs a CtrlBar icon, so request its insertion if enabled
  //    locally
  const wxString shareLocn = GetXgribDataDirectory();
  // Initialize catalog file
  wxString local_grib_catalog = "sources.json";
  wxString data_path;
  wxString smokeTestPrivateData;
  wxString smokeTestEnabled;
  const bool useSmokeTestPrivateData =
      wxGetEnv("XGRIB_TEST_OPEN_GENERATOR", &smokeTestEnabled) &&
      smokeTestEnabled == "1" &&
      wxGetEnv("XGRIB_TEST_PRIVATE_DATA_DIR", &smokeTestPrivateData) &&
      !smokeTestPrivateData.empty();
  if (useSmokeTestPrivateData) {
    data_path = smokeTestPrivateData;
  } else {
    data_path = *GetpPrivateApplicationDataLocation() +
                wxFileName::GetPathSeparator() + "xgrib_pi";
  }
  if (!wxDirExists(data_path)) {
    wxFileName::Mkdir(data_path, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
  }
  m_local_sources_catalog =
      data_path + wxFileName::GetPathSeparator() + local_grib_catalog;
  m_world_models_catalog = wxFileName(data_path, xgrib::kWorldGribModelsFile).GetFullPath();
  if (!wxFileExists(m_local_sources_catalog)) {
    wxCopyFile(shareLocn + local_grib_catalog, m_local_sources_catalog);
  }
  if (m_bGRIBShowIcon) {
#ifdef __OCPN__ANDROID__
    // The desktop SVG has a fixed 32px size and no viewBox, leaving a tiny
    // drawing inside OpenCPN's touch-sized Android toolbar slot.
    wxString normalIcon = shareLocn + "grib-android.svg";
    wxString toggledIcon = normalIcon;
    wxString rolloverIcon = normalIcon;
#else
    wxString normalIcon = shareLocn + "grib.svg";
    wxString toggledIcon = shareLocn + "grib_toggled.svg";
    wxString rolloverIcon = shareLocn + "grib_rollover.svg";
#endif

    wxLogMessage(normalIcon);
    m_leftclick_tool_id = InsertPlugInToolSVG(
        "", normalIcon, rolloverIcon, toggledIcon, wxITEM_CHECK, _("xGRIB"), "",
        nullptr, GRIB_TOOL_POSITION, 0, this);
  }

  if (!QualifyCtrlBarPosition(m_CtrlBarxy, m_CtrlBar_Sizexy)) {
    m_CtrlBarxy = wxPoint(20, 60);  // reset to the default position
    m_CursorDataxy = wxPoint(20, 170);
  }

  wxString smokeTestFile;
  wxString smokeTestGenerator;
  const bool openSmokeFile = wxGetEnv("XGRIB_TEST_OPEN_FILE", &smokeTestFile) &&
                             wxFileExists(smokeTestFile);
  const bool openSmokeGenerator =
      wxGetEnv("XGRIB_TEST_OPEN_GENERATOR", &smokeTestGenerator) &&
      smokeTestGenerator == "1";
  wxString openMessageFlag;
  const bool openSmokeViaMessage =
      wxGetEnv("XGRIB_TEST_OPEN_FILE_MESSAGE", &openMessageFlag) &&
      openMessageFlag == "1";
  if (openSmokeFile || openSmokeGenerator) {
    wxTheApp->CallAfter([this, smokeTestFile, openSmokeFile,
                         openSmokeGenerator, openSmokeViaMessage]() {
      if (m_bBundledGribConflict) {
        wxLogWarning(
            "xGRIB smoke test skipped because bundled GRIB is enabled");
        return;
      }
      if (openSmokeFile && openSmokeViaMessage) {
        // Exercise the public handler from a genuinely unopened viewer in
        // disposable native runtime tests, including Unicode file paths.
        wxJSONValue request;
        wxJSONWriter writer;
        wxString id = "GRIB_APPLY_JSON_CONFIG", body;
        request["grib_file"] = smokeTestFile + ".missing";
        request["show"] = true;
        writer.Write(request, body);
        SetPluginMessage(id, body);
        bool passed = m_pGribCtrlBar == nullptr;
        request["grib_file"] = smokeTestFile;
        request["show"] = false;
        writer.Write(request, body);
        SetPluginMessage(id, body);
        passed &= m_pGribCtrlBar == nullptr;
        request["show"] = true;
        writer.Write(request, body);
        SetPluginMessage(id, body);
        passed &= m_pGribCtrlBar && m_pGribCtrlBar->IsShown();
        if (m_pGribCtrlBar) {
          const bool wind = m_pGribCtrlBar->m_bDataPlot[GribOverlaySettings::WIND];
          m_pGribCtrlBar->m_bDataPlot[GribOverlaySettings::WIND] = false;
          SetPluginMessage(id, body);
          passed &= m_pGribCtrlBar->IsShown() &&
              !m_pGribCtrlBar->m_bDataPlot[GribOverlaySettings::WIND] &&
              m_pGribCtrlBar->m_bGRIBActiveFile &&
              m_pGribCtrlBar->m_bGRIBActiveFile->IsOK() &&
              m_pGribCtrlBar->m_bGRIBActiveFile->GetFileNames()[0] == smokeTestFile;
          m_pGribCtrlBar->m_bDataPlot[GribOverlaySettings::WIND] = wind;
          m_pGribCtrlBar->UpdateTrackingControl();
        }
        wxLogMessage("XGRIB_EXTERNAL_OPEN_CONTRACT passed=%d cold=1 repeated=1 preferences=1", passed ? 1 : 0);
      } else {
        OnToolbarToolCallback(m_leftclick_tool_id);
        if (m_pGribCtrlBar && openSmokeFile) {
          m_pGribCtrlBar->OpenGeneratedGrib(smokeTestFile);
          wxLogMessage("xGRIB smoke test opened: %s", smokeTestFile);
        }
      }
      if (m_pGribCtrlBar && openSmokeGenerator) {
        m_pGribCtrlBar->ShowEnvironmentalGenerator();
        wxLogMessage("xGRIB smoke test opened environmental generator dialog");
      }
    });
  }

  return (WANTS_LATE_INIT | WANTS_OVERLAY_CALLBACK | WANTS_OPENGL_OVERLAY_CALLBACK |
          WANTS_CURSOR_LATLON | WANTS_TOOLBAR_CALLBACK | INSTALLS_TOOLBAR_TOOL |
          WANTS_CONFIG | WANTS_PREFERENCES | WANTS_PLUGIN_MESSAGING |
          WANTS_ONPAINT_VIEWPORT | WANTS_MOUSE_EVENTS | WANTS_NMEA_EVENTS);
}

// Message delivery is synchronous. The host does not route replies to us
// until after Init has returned. Never answer our own version request.
void grib_pi::LateInit() {
  if (m_bBundledGribConflict)
    WarnGribConflict();
  else
    CheckGribProvider();
}

void grib_pi::WarnGribConflict() {
  if (GribRestartRequired()) return;
  RequireGribRestart();
  wxLogMessage("xGRIB inactive: GRIB conflict. Restart required.");
  auto* parent = GetOCPNCanvasWindow();
  if (!parent) return;
  OCPNMessageBox_PlugIn(
      parent, _("GRIB and xGRIB cannot run together.\n\n"
        "To use xGRIB, close the GRIB viewer first. In Plugin Manager, "
        "disable GRIB, leave xGRIB enabled and press OK.\n\n"
        "Fully exit and restart OpenCPN. xGRIB will stay inactive until then."),
      _("xGRIB is inactive"), wxOK | wxICON_WARNING);
}

void grib_pi::CheckGribProvider() {
  if (!m_jasperInitialized || m_bBundledGribConflict || m_probingGrib) return;
  m_probingGrib = true;
  SendPluginMessage("GRIB_VERSION_REQUEST", "{}");
  m_probingGrib = false;
  if (!m_bBundledGribConflict) return;

  // Another provider became active after our initial configuration check.
  // Stop the viewer without unloading code from inside a plugin callback.
  if (m_pGribCtrlBar) m_pGribCtrlBar->Close();
  WarnGribConflict();
}

bool grib_pi::DeInit(void) {
  if (!m_jasperInitialized) return true;

  // Reset timeline to system time before shutting down
  SendTimelineMessage(wxInvalidDateTime);

  if (m_pGribCtrlBar) {
    m_pGribCtrlBar->SaveState();
    // DeInit deletes the dialog before the plugin library is unloaded.
    m_DialogStyleChanged = false;
    m_pGribCtrlBar->Close();
    delete m_pGribCtrlBar;
    m_pGribCtrlBar = nullptr;
  }

  delete m_pGRIBOverlayFactory;
  m_pGRIBOverlayFactory = nullptr;

#ifdef __OCPN__ANDROID__
  // wxQt destroys native widgets with deleteLater(). Finish those deletions
  // before a hot plugin replacement unloads our Qt delegates and event filters.
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
#endif

  if (m_jasperInitialized) {
#if defined(JAS_VERSION_MAJOR) && JAS_VERSION_MAJOR >= 2
    jas_cleanup_thread();
    jas_cleanup_library();
#else
    jas_cleanup();
#endif
    m_jasperInitialized = false;
  }

  return true;
}

int grib_pi::GetAPIVersionMajor() { return MY_API_VERSION_MAJOR; }

int grib_pi::GetAPIVersionMinor() { return MY_API_VERSION_MINOR; }

int grib_pi::GetPlugInVersionMajor() { return PLUGIN_VERSION_MAJOR; }

int grib_pi::GetPlugInVersionMinor() { return PLUGIN_VERSION_MINOR; }

int grib_pi::GetPlugInVersionPatch() { return PLUGIN_VERSION_PATCH; }

int grib_pi::GetPlugInVersionPost() { return PLUGIN_VERSION_TWEAK; }

wxBitmap* grib_pi::GetPlugInBitmap() {
#ifdef __OCPN__ANDROID__
  if (m_panelBitmap && m_panelBitmap->IsOk()) return m_panelBitmap.get();
  // The host also owns the fallback when plugin data is missing.
  return opencpn_plugin::GetPlugInBitmap();
#else
  // An incomplete installation must still expose a usable manager icon.
  // Older wxQt hosts dereference bitmap ref-data without checking IsOk().
  return m_panelBitmap.IsOk() ? &m_panelBitmap : _img_grib_pi;
#endif
}

wxString grib_pi::GetCommonName() { return "xGRIB"; }

wxString grib_pi::GetShortDescription() {
  if (m_bBundledGribConflict)
    return _("xGRIB inactive. Disable GRIB in Plugin Manager and restart OpenCPN.");
  return _("xGRIB display and environmental GRIB generator for OpenCPN");
}

wxString grib_pi::GetLongDescription() {
  if (m_bBundledGribConflict) return GetShortDescription();
  return _(
      "xGRIB PlugIn for OpenCPN\n\
Provides basic GRIB file overlay capabilities for several GRIB file types\n\
and a request function to get GRIB files by eMail.\n\n\
Supported GRIB data include:\n\
- wind direction and speed (at 10 m)\n\
- wind gust\n\
- surface pressure\n\
- rainfall\n\
- cloud cover\n\
- significant wave height and direction\n\
- air surface temperature (at 2 m)\n\
- sea surface temperature\n\
- surface current direction and speed\n\
- Convective Available Potential Energy (CAPE)\n\
- wind, altitude, temperature and relative humidity at 300, 500, 700, 850 hPa.");
}

void grib_pi::SetDefaults(void) {}

int grib_pi::GetToolBarToolCount(void) { return m_bBundledGribConflict ? 0 : 1; }

bool grib_pi::MouseEventHook(wxMouseEvent& event) {
  if (!m_bBundledGribConflict && m_pGribCtrlBar && m_pGribCtrlBar->pReq_Dialog)
    return m_pGribCtrlBar->pReq_Dialog->MouseEventHook(event);
  return false;
}

void grib_pi::ShowPreferencesDialog(wxWindow* parent) {
  if (m_bBundledGribConflict || !m_jasperInitialized) return;
  GribPreferencesDialog* Pref = new GribPreferencesDialog(parent);

  DimeWindow(Pref);     // aplly global colours scheme
  SetDialogFont(Pref);  // Apply global font

  Pref->m_cbUseHiDef->SetValue(m_bGRIBUseHiDef);
  Pref->m_cbUseGradualColors->SetValue(m_bGRIBUseGradualColors);
  Pref->m_cbDrawBarbedArrowHead->SetValue(m_bDrawBarbedArrowHead);
  Pref->m_cZoomToCenterAtInit->SetValue(m_bZoomToCenterAtInit);
  Pref->m_cbCopyFirstCumulativeRecord->SetValue(m_bCopyFirstCumRec);
  Pref->m_cbCopyMissingWaveRecord->SetValue(m_bCopyMissWaveRec);
  Pref->m_rbLoadOptions->SetSelection(m_bLoadLastOpenFile);
  Pref->m_rbStartOptions->SetSelection(m_bStartOptions);

  if (Pref->m_textDirectory) {  // not present on Android
    wxFileConfig* pConf = GetOCPNConfigObject();
    if (pConf) {
      wxString l_grib_dir;
      pConf->SetPath(_T ( "/Directories" ));
      pConf->Read(_T ( "xGRIBDirectory" ), &l_grib_dir);
      Pref->m_grib_dir_sel = l_grib_dir;
      Pref->m_textDirectory->ChangeValue(l_grib_dir);
    }
  }

#ifdef __WXMSW__
  int val = (m_GribIconsScaleFactor * 10.) - 10;
  Pref->m_sIconSizeFactor->SetValue(val);
#endif

#ifdef __OCPN__ANDROID__
  if (m_parent_window) {
    int xmax = m_parent_window->GetSize().GetWidth();
    int ymax = m_parent_window->GetParent()
                   ->GetSize()
                   .GetHeight();  // This would be the Options dialog itself
    Pref->SetSize(xmax, ymax);
    Pref->Layout();
    Pref->Move(0, 0);
  }
  Pref->Show();
#else
  // Constrain size on small displays

  int display_width, display_height;
  wxDisplaySize(&display_width, &display_height);
  int char_width = GetOCPNCanvasWindow()->GetCharWidth();
  int char_height = GetOCPNCanvasWindow()->GetCharHeight();
  if (display_height < 600) {
    wxSize canvas_size = GetOCPNCanvasWindow()->GetSize();
    Pref->SetMaxSize(GetOCPNCanvasWindow()->GetSize());
    Pref->SetSize(wxSize(60 * char_width, canvas_size.x * 8 / 10));
    Pref->CentreOnScreen();
  } else {
    Pref->SetMaxSize(GetOCPNCanvasWindow()->GetSize());
    Pref->SetSize(wxSize(60 * char_width, 32 * char_height));
  }

  Pref->ShowModal();
#endif
}

void grib_pi::UpdatePrefs(GribPreferencesDialog* Pref) {
  m_bGRIBUseHiDef = Pref->m_cbUseHiDef->GetValue();
  m_bGRIBUseGradualColors = Pref->m_cbUseGradualColors->GetValue();
  m_bLoadLastOpenFile = Pref->m_rbLoadOptions->GetSelection();
  m_bDrawBarbedArrowHead = Pref->m_cbDrawBarbedArrowHead->GetValue();
  m_bZoomToCenterAtInit = Pref->m_cZoomToCenterAtInit->GetValue();
  m_bZoomToCenterAtInitExplicit = true;
#ifdef __WXMSW__
  double val = Pref->m_sIconSizeFactor->GetValue();
  m_GribIconsScaleFactor = 1. + (val / 10);
#endif

  if (m_pGRIBOverlayFactory)
    m_pGRIBOverlayFactory->SetSettings(m_bGRIBUseHiDef, m_bGRIBUseGradualColors,
                                       m_bDrawBarbedArrowHead);

  int updatelevel = 0;

  if (m_bStartOptions != Pref->m_rbStartOptions->GetSelection()) {
    m_bStartOptions = Pref->m_rbStartOptions->GetSelection();
    updatelevel = 1;
  }

  bool copyrec = Pref->m_cbCopyFirstCumulativeRecord->GetValue();
  bool copywave = Pref->m_cbCopyMissingWaveRecord->GetValue();
  if (m_bCopyFirstCumRec != copyrec || m_bCopyMissWaveRec != copywave) {
    m_bCopyFirstCumRec = copyrec;
    m_bCopyMissWaveRec = copywave;
    updatelevel = 3;
  }

  if (m_pGribCtrlBar) {
    switch (updatelevel) {
      case 0:
        break;
      case 3:
        // rebuild current activefile with new parameters and rebuil data list
        // with current index
        if (m_pGribCtrlBar->m_bGRIBActiveFile)
          m_pGribCtrlBar->OpenForecast(
              m_pGribCtrlBar->m_bGRIBActiveFile->GetFileNames());
        break;
      case 2:
        // only rebuild  data list with current index and new timezone
        // This no longer applicable because the timezone is set in the
        // OpenCPN core global settings (Options -> Display -> General)
        m_pGribCtrlBar->PopulateComboDataList();
        m_pGribCtrlBar->TimelineChanged();
        break;
      case 1:
        // only re-compute the best forecast
        m_pGribCtrlBar->ComputeBestForecastForNow();
        break;
    }
    if (Pref->m_grib_dir_sel.Length()) {
      m_pGribCtrlBar->m_grib_dir = Pref->m_grib_dir_sel;
      m_pGribCtrlBar->m_file_names.Clear();
    }
  }

  if (Pref->m_grib_dir_sel.Length()) {
    wxFileConfig* pConf = GetOCPNConfigObject();
    if (pConf) {
      pConf->SetPath(_T ( "/Directories" ));
      pConf->Write(_T ( "xGRIBDirectory" ), Pref->m_grib_dir_sel);
      pConf->DeleteGroup(_T ( "/Settings/xGRIB/FileNames" ));
      pConf->Flush();
    }
  }
  SaveConfig();
}

bool grib_pi::QualifyCtrlBarPosition(
    wxPoint position,
    wxSize size) {  // Make sure drag bar (title bar) or grabber always screen
  bool b_reset_pos = false;
#ifdef __WXMSW__
  //  Support MultiMonitor setups which an allow negative window positions.
  //  If the requested window does not intersect any installed monitor,
  //  then default to simple primary monitor positioning.
  RECT frame_title_rect;
  frame_title_rect.left = position.x;
  frame_title_rect.top = position.y;
  frame_title_rect.right = position.x + size.x;
  frame_title_rect.bottom = m_DialogStyle == ATTACHED_HAS_CAPTION
                                ? position.y + 30
                                : position.y + size.y;

  if (nullptr == MonitorFromRect(&frame_title_rect, MONITOR_DEFAULTTONULL))
    b_reset_pos = true;
#else
  wxRect window_title_rect;  // conservative estimate
  window_title_rect.x = position.x;
  window_title_rect.y = position.y;
  window_title_rect.width = size.x;
  window_title_rect.height =
      m_DialogStyle == ATTACHED_HAS_CAPTION ? 30 : size.y;

  wxRect ClientRect = wxGetClientDisplayRect();
  if (!ClientRect.Intersects(window_title_rect)) b_reset_pos = true;

#endif
  return !b_reset_pos;
}

void grib_pi::MoveDialog(wxDialog* dialog, wxPoint position) {
  //  Use the application frame to bound the control bar position.
#ifdef __OCPN__ANDROID__
  // Android plugins have their own statically linked wxWidgets globals, so
  // wxTheApp can be null even while the host application's canvas is live.
  wxWindow* frame = m_parent_window ? m_parent_window->GetParent() : nullptr;
#else
  wxWindow* frame = wxTheApp ? wxTheApp->GetTopWindow() : nullptr;
#endif
  if (!frame) return;

  wxPoint p = frame->ScreenToClient(position);
  // Check and ensure there is always a "grabb" zone always visible wathever the
  // dialoue size is.
  if (p.x + dialog->GetSize().GetX() > frame->GetClientSize().GetX())
    p.x = std::max(0, frame->GetClientSize().GetX() - dialog->GetSize().GetX());
  if (p.y + dialog->GetSize().GetY() > frame->GetClientSize().GetY())
    p.y = std::max(0, frame->GetClientSize().GetY() - dialog->GetSize().GetY());

#ifdef __WXGTK__
  dialog->Move(0, 0);
#endif
  dialog->Move(frame->ClientToScreen(p));
}

void grib_pi::OnToolbarToolCallback(int id) {
  if (id >= 0) CheckGribProvider();

  if (m_bBundledGribConflict) {
    if (m_leftclick_tool_id >= 0)
      SetToolbarItemState(m_leftclick_tool_id, false);
    return;
  }

  bool starting = false;

  double scale_factor =
      GetOCPNGUIToolScaleFactor_PlugIn() * OCPN_GetWinDIPScaleFactor();
#ifdef __WXMSW__
  scale_factor *= m_GribIconsScaleFactor;
#endif
  if (scale_factor != m_GUIScaleFactor) starting = true;

  if (!m_pGribCtrlBar) {
    starting = true;
    long style = m_DialogStyle == ATTACHED_HAS_CAPTION
                     ? wxCAPTION | wxCLOSE_BOX | wxSYSTEM_MENU
                     : wxBORDER_NONE | wxSYSTEM_MENU;
#ifndef __OCPN__ANDROID__
    style |= wxRESIZE_BORDER;
#endif
#ifdef __WXOSX__
    style |= wxSTAY_ON_TOP;
#endif
    m_pGribCtrlBar = new GRIBUICtrlBar(m_parent_window, wxID_ANY, wxEmptyString,
                                       wxDefaultPosition, wxDefaultSize, style,
                                       this, scale_factor);
    m_pGribCtrlBar->SetScaledBitmap(scale_factor);

    wxMenu* dummy = new wxMenu("Plugin");
    wxMenuItem* table =
        new wxMenuItem(dummy, wxID_ANY, wxString(_("Weather table")),
                       wxEmptyString, wxITEM_NORMAL);
    /* Menu font do not work properly for MSW (wxWidgets 3.2.1)
    #ifdef __WXMSW__
        wxFont *qFont = OCPNGetFont(_("Menu"));
        table->SetFont(*qFont);
    #endif
    */
    m_MenuItem = AddCanvasContextMenuItem(table, this);
    SetCanvasContextMenuItemViz(m_MenuItem, false);

    // Create the drawing factory
    m_pGRIBOverlayFactory = new GRIBOverlayFactory(*m_pGribCtrlBar);
    m_pGRIBOverlayFactory->SetMessageFont();
    m_pGRIBOverlayFactory->SetParentSize(m_display_width, m_display_height);
    m_pGRIBOverlayFactory->SetSettings(m_bGRIBUseHiDef, m_bGRIBUseGradualColors,
                                       m_bDrawBarbedArrowHead);

    m_pGribCtrlBar->OpenFile(m_bLoadLastOpenFile == 0);
  }

  // Toggle GRIB overlay display
  if (id >= 0) m_bShowGrib = !m_bShowGrib;

  //    Toggle dialog?
  if (m_bShowGrib || id < 0) {
    // A new file could have been added since grib plugin opened
    if (!starting && m_bLoadLastOpenFile == 0) {
      m_pGribCtrlBar->OpenFile(true);
      starting = true;
    }
    // the dialog font could have been changed since grib plugin opened
    if (m_pGribCtrlBar->GetFont() != *OCPNGetFont(_("Dialog"))) starting = true;
    if (starting) {
      m_pGRIBOverlayFactory->SetMessageFont();
      SetDialogFont(m_pGribCtrlBar);
      m_GUIScaleFactor = scale_factor;
      m_pGribCtrlBar->SetScaledBitmap(m_GUIScaleFactor);
      m_pGribCtrlBar->SetDialogsStyleSizePosition(true);
      m_pGribCtrlBar->Refresh();
    } else {
      MoveDialog(m_pGribCtrlBar, GetCtrlBarXY());
      if (m_DialogStyle >> 1 == SEPARATED) {
        MoveDialog(m_pGribCtrlBar->GetCDataDialog(), GetCursorDataXY());
        m_pGribCtrlBar->GetCDataDialog()->Show(m_pGribCtrlBar->m_CDataIsShown);
      }
#ifdef __OCPN__ANDROID__
      m_pGribCtrlBar->SetDialogsStyleSizePosition(true);
      m_pGribCtrlBar->Refresh();
#endif
    }
    if (id >= 0) m_pGribCtrlBar->Show();
    if (m_pGribCtrlBar->m_bGRIBActiveFile) {
      if (m_pGribCtrlBar->m_bGRIBActiveFile->IsOK()) {
        ArrayOfGribRecordSets* rsa =
            m_pGribCtrlBar->m_bGRIBActiveFile->GetRecordSetArrayPtr();
        if (rsa->GetCount() > 1) {
          SetCanvasContextMenuItemViz(m_MenuItem, true);
        }
        if (rsa->GetCount() >= 1) {  // XXX Should be only on Show
          SendTimelineMessage(m_pGribCtrlBar->TimelineTime());
        }
      }
    }
    // Toggle is handled by the CtrlBar but we must keep plugin manager b_toggle
    // updated to actual status to ensure correct status upon CtrlBar rebuild
    SetToolbarItemState(m_leftclick_tool_id, m_bShowGrib);

    // Do an automatic "zoom-to-center" on the overlay canvas if set in
    // Preferences
    if (m_pGribCtrlBar && m_bZoomToCenterAtInit) {
      m_pGribCtrlBar->DoZoomToCenter();
    }

    RequestRefresh(m_parent_window);  // refresh main window
  } else
    m_pGribCtrlBar->Close();
}

void grib_pi::OnGribCtrlBarClose() {
  m_bShowGrib = false;
  SetToolbarItemState(m_leftclick_tool_id, m_bShowGrib);

  m_pGribCtrlBar->Hide();

  SaveConfig();

  SetCanvasContextMenuItemViz(m_MenuItem, false);

  RequestRefresh(m_parent_window);  // refresh main window

  if (::wxIsBusy()) ::wxEndBusyCursor();

#ifdef __OCPN__ANDROID__
  // Keep the selected forecast available to routing while its UI is hidden.
  // Destroying this control on every Close recreated it with the newest file
  // when a GRIB_VALUES/GRIB_TIMELINE_RECORD request arrived, silently changing
  // the forecast used by the routing calculation. Genuine style changes still
  // follow the normal rebuild path below.
#endif

  if (m_DialogStyleChanged) {
    m_pGribCtrlBar->Destroy();
    m_pGribCtrlBar = nullptr;
    m_DialogStyleChanged = false;
  }
}

void grib_pi::OnGribCtrlBarDestroyed(GRIBUICtrlBar* ctrlBar) {
  if (m_pGribCtrlBar == ctrlBar) m_pGribCtrlBar = nullptr;
}

bool grib_pi::RenderOverlay(wxDC& dc, PlugIn_ViewPort* vp) { return false; }

bool grib_pi::DoRenderOverlay(wxDC& dc, PlugIn_ViewPort* vp, int canvasIndex) {
  if (m_bBundledGribConflict || !m_pGribCtrlBar ||
      !m_pGribCtrlBar->IsShown() || !m_pGRIBOverlayFactory)
    return false;

  m_pGRIBOverlayFactory->RenderGribOverlay(dc, vp);
  if (PluginGetFocusCanvas() == GetCanvasByIndex(canvasIndex)) {
    m_pGribCtrlBar->SetViewPortWithFocus(vp);
  }

  if (GetCanvasByIndex(canvasIndex) == GetCanvasUnderMouse()) {
    m_pGribCtrlBar->SetViewPortUnderMouse(vp);
    if (m_pGribCtrlBar->pReq_Dialog &&
        GetCanvasIndexUnderMouse() ==
            m_pGribCtrlBar->pReq_Dialog->GetBoundingBoxCanvasIndex()) {
      m_pGribCtrlBar->pReq_Dialog->RenderZoneOverlay(dc);
    }
  }
  if (::wxIsBusy()) ::wxEndBusyCursor();
  return true;
}

bool grib_pi::RenderGLOverlay(wxGLContext* pcontext, PlugIn_ViewPort* vp) {
  return false;
}

bool grib_pi::DoRenderGLOverlay(wxGLContext* pcontext, PlugIn_ViewPort* vp,
                                int canvasIndex) {
  if (m_bBundledGribConflict || !m_pGribCtrlBar ||
      !m_pGribCtrlBar->IsShown() || !m_pGRIBOverlayFactory)
    return false;

  m_pGRIBOverlayFactory->RenderGLGribOverlay(pcontext, vp);
  if (PluginGetFocusCanvas() == GetCanvasByIndex(canvasIndex)) {
    m_pGribCtrlBar->SetViewPortWithFocus(vp);
  }

  if (GetCanvasByIndex(canvasIndex) == GetCanvasUnderMouse()) {
    m_pGribCtrlBar->SetViewPortUnderMouse(vp);
    if (m_pGribCtrlBar->pReq_Dialog &&
        GetCanvasIndexUnderMouse() ==
            m_pGribCtrlBar->pReq_Dialog->GetBoundingBoxCanvasIndex()) {
      m_pGribCtrlBar->pReq_Dialog->RenderGlZoneOverlay();
    }
  }

  if (::wxIsBusy()) ::wxEndBusyCursor();

#ifdef __OCPN__ANDROID__
  m_pGribCtrlBar->Raise();  // Control bar should always be visible
#endif

  return true;
}

bool grib_pi::RenderGLOverlayMultiCanvas(wxGLContext* pcontext,
                                         PlugIn_ViewPort* vp, int canvasIndex) {
  return DoRenderGLOverlay(pcontext, vp, canvasIndex);
}

bool grib_pi::RenderOverlayMultiCanvas(wxDC& dc, PlugIn_ViewPort* vp,
                                       int canvasIndex) {
  return DoRenderOverlay(dc, vp, canvasIndex);
}

void grib_pi::SetCursorLatLon(double lat, double lon) {
  if (m_pGribCtrlBar && m_pGribCtrlBar->IsShown())
    m_pGribCtrlBar->SetCursorLatLon(lat, lon);
}

void grib_pi::OnContextMenuItemCallback(int id) {
  if (m_bBundledGribConflict || !m_pGribCtrlBar ||
      !m_pGribCtrlBar->m_bGRIBActiveFile) return;
  m_pGribCtrlBar->ContextMenuItemCallback(id);
}

void grib_pi::SetDialogFont(wxWindow* dialog, wxFont* font) {
  dialog->SetFont(*font);
  wxWindowList list = dialog->GetChildren();
  auto node = list.GetFirst();
  for (size_t i = 0; i < list.GetCount(); i++) {
    wxWindow* win = node->GetData();
    win->SetFont(*font);
    node = node->GetNext();
  }
  dialog->Fit();
  dialog->Refresh();
}

xgrib::ForecastLoadLimits grib_pi::AvailableForecastMemory() {
  std::erase_if(m_forecasts, [](const auto& handle) { return handle.expired(); });
  std::uint64_t retainedBytes = 0;
  for (const auto& handle : m_forecasts) {
    if (auto owner = handle.lock())
      retainedBytes += owner->DecodedBytes();
  }
  return xgrib::ForecastLimits(xgrib::MeasureForecastMemoryHeadroom(), retainedBytes);
}

void grib_pi::TrackForecast(const std::shared_ptr<GRIBFile>& forecast) {
  m_forecasts.emplace_back(forecast);
}

wxString grib_pi::ForecastGridDetails() const {
  const auto file = m_pGribCtrlBar ? m_pGribCtrlBar->m_bGRIBActiveFile : nullptr;
  return file ? file->GridDetails() : wxString{};
}

void grib_pi::SetPluginMessage(wxString& message_id, wxString& message_body) {
  if (m_probingGrib) {
    if (message_id == "GRIB_VERSION") m_bBundledGribConflict = true;
    return;
  }
  if (m_bBundledGribConflict || !m_jasperInitialized) return;
  if (message_id == "OpenCPN Config") {
    CheckGribProvider();
    return;
  }
  if (message_id == "GRIB_VALUES_REQUEST") {
    if (!m_pGribCtrlBar) OnToolbarToolCallback(-1);

    // lat, lon, time, what
    wxJSONReader r;
    wxJSONValue v;
    r.Parse(message_body, &v);
    if (!v.HasMember("Day")) {
      // bogus or loading grib
      SendPluginMessage(wxString("GRIB_VALUES"), "");
      return;
    }
    wxDateTime time(v["Day"].AsInt(), (wxDateTime::Month)v["Month"].AsInt(),
                    v["Year"].AsInt(), v["Hour"].AsInt(), v["Minute"].AsInt(),
                    v["Second"].AsInt());
    double lat = v["lat"].AsDouble();
    double lon = v["lon"].AsDouble();

    if (m_pGribCtrlBar) {
      if (v.HasMember("WIND SPEED")) {
        double vkn, ang;
        if (m_pGribCtrlBar->getTimeInterpolatedValues(
                vkn, ang, Idx_WIND_VX, Idx_WIND_VY, lon, lat, time) &&
            vkn != GRIB_NOTDEF) {
          v["Type"] = wxString("Reply");
          v["WIND SPEED"] = vkn;
          v["WIND DIR"] = ang;
        } else {
          v.Remove("WIND SPEED");
          v.Remove("WIND DIR");
        }
      }
      if (v.HasMember("CURRENT SPEED")) {
        double vkn, ang;
        if (m_pGribCtrlBar->getTimeInterpolatedValues(
                vkn, ang, Idx_SEACURRENT_VX, Idx_SEACURRENT_VY, lon, lat,
                time) &&
            vkn != GRIB_NOTDEF) {
          v["Type"] = wxString("Reply");
          v["CURRENT SPEED"] = vkn;
          v["CURRENT DIR"] = ang;
        } else {
          v.Remove("CURRENT SPEED");
          v.Remove("CURRENT DIR");
        }
      }
      if (v.HasMember("GUST")) {
        double vkn = m_pGribCtrlBar->getTimeInterpolatedValue(Idx_WIND_GUST,
                                                              lon, lat, time);
        if (vkn != GRIB_NOTDEF) {
          v["Type"] = wxString("Reply");
          v["GUST"] = vkn;
        } else
          v.Remove("GUST");
      }
      if (v.HasMember("SWELL")) {
        double vkn = m_pGribCtrlBar->getTimeInterpolatedValue(Idx_HTSIGW, lon,
                                                              lat, time);
        if (vkn != GRIB_NOTDEF) {
          v["Type"] = wxString("Reply");
          v["SWELL"] = vkn;
        } else
          v.Remove("SWELL");
      }

      wxJSONWriter w;
      wxString out;
      w.Write(v, out);
      SendPluginMessage(wxString("GRIB_VALUES"), out);
    }
  } else if (message_id == "WR_READ_ONLY_GRIB_REQUEST") {
    if (!m_pGribCtrlBar) return;
    const auto file = m_pGribCtrlBar->m_bGRIBActiveFile;
    if (!file || !file->IsOK()) return;
    wxJSONValue reply;
    if (wxJSONReader().Parse(message_body, &reply) != 0 ||
        !reply.HasMember("RequestToken") ||
        reply["Version"].AsInt() != kReadOnlyGribForecastVersion)
      return;
    const auto& source = *file->GetRecordSetArrayPtr();
    if (source.IsEmpty()) return;

    using FileOwner = std::shared_ptr<GRIBFile>;
    static const int module_anchor = 0;
    const ReadOnlyGribForecastLeaseV1 lease{
        &file, &module_anchor,
        [](const void* context) noexcept -> void* {
          return new (std::nothrow) FileOwner(*static_cast<const FileOwner*>(context));
        },
        [](void* handle) noexcept { delete static_cast<FileOwner*>(handle); }};
    try {
      std::vector<const GribRecordSet*> rows;
      rows.reserve(source.GetCount());
      for (std::size_t i = 0; i < source.GetCount(); ++i)
        rows.push_back(&source.Item(i));
      const auto pointer = [](const void* address) {
        char text[64];
        snprintf(text, sizeof text, "%p", address);
        return wxString::From8BitData(text);
      };
      reply["Lease"] = pointer(&lease);
      reply["LeaseSize"] = static_cast<int>(sizeof(lease));
      reply["Records"] = pointer(rows.data());
      reply["Count"] = static_cast<int>(rows.size());
      reply["DecodedBytes"] = wxString::Format("%llu",
          static_cast<unsigned long long>(file->DecodedBytes()));
      reply["ForecastGridDetails"] = file->GridDetails();
      reply["SetSize"] = static_cast<int>(sizeof(GribRecordSet));
      reply["GridSize"] = static_cast<int>(sizeof(GribRecord));
      reply["Fields"] = static_cast<int>(Idx_COUNT);
      // Both descriptors are borrowed only for this synchronous message.
      wxString message;
      wxJSONWriter().Write(reply, message);
      SendPluginMessage("WR_READ_ONLY_GRIB_REPLY", message);
    } catch (const std::bad_alloc&) {
      // An unanswered request lets Weather Routing use the timeline service.
    }
  } else if (message_id == "GRIB_VERSION_REQUEST") {
    wxJSONValue v;
    v["GribVersionMinor"] = GetAPIVersionMinor();
    v["GribVersionMajor"] = GetAPIVersionMajor();

    wxJSONWriter w;
    wxString out;
    w.Write(v, out);
    SendPluginMessage(wxString("GRIB_VERSION"), out);
  } else if (message_id == "GRIB_TIMELINE_REQUEST") {
    SendTimelineMessage(m_pGribCtrlBar ? m_pGribCtrlBar->TimelineTime()
                                       : wxDateTime::Now());
  } else if (message_id == "GRIB_TIMELINE_RECORD_REQUEST") {
    wxJSONReader r;
    wxJSONValue v;
    r.Parse(message_body, &v);
    wxDateTime time;
    wxLongLong_t epochSeconds = 0;
    if (v.HasMember("EpochSeconds") &&
        v["EpochSeconds"].AsString().ToLongLong(&epochSeconds)) {
      time = wxDateTime(static_cast<time_t>(epochSeconds));
    } else {
      // Legacy compatibility: historical GRIB clients send split fields.
      time.Set(v["Day"].AsInt(), (wxDateTime::Month)v["Month"].AsInt(),
               v["Year"].AsInt(), v["Hour"].AsInt(), v["Minute"].AsInt(),
               v["Second"].AsInt());
    }

    if (!m_pGribCtrlBar) OnToolbarToolCallback(-1);

    GribTimelineRecordSet* set =
        m_pGribCtrlBar ? m_pGribCtrlBar->GetTimeLineRecordSet(time) : nullptr;

    char ptr[64];
    snprintf(ptr, sizeof ptr, "%p", set);

    v["GribVersionMajor"] = xgrib::kGribProtocolVersionMajor;
    v["GribVersionMinor"] = xgrib::kGribProtocolVersionMinor;
    v["TimelineSetPtr"] = wxString::From8BitData(ptr);
    v["ForecastGridDetails"] = set ? ForecastGridDetails() : wxString{};

    wxJSONWriter w;
    wxString out;
    w.Write(v, out);
    SendPluginMessage(wxString("GRIB_TIMELINE_RECORD"), out);
    delete m_pLastTimelineSet;
    m_pLastTimelineSet = set;
  }

  else if (message_id == "GRIB_APPLY_JSON_CONFIG") {
    const auto request = xgrib::ParseGribOpenRequest(message_body);
    if (!request.valid) return;
    const bool display = request.RequestsDisplay();
    if (display) {
      // A missing file must not create a viewer or replace its current data.
      if (!wxFileExists(request.file)) {
        wxLogWarning("xGRIB: requested GRIB does not exist: %s", request.file);
        return;
      }
      if (!m_pGribCtrlBar) OnToolbarToolCallback(-1);
    }
    if (!m_pGribCtrlBar) return;

    wxLogMessage("Got GRIB_APPLY_JSON_CONFIG");
    const bool sameFile = m_pGribCtrlBar->m_bGRIBActiveFile &&
        m_pGribCtrlBar->m_bGRIBActiveFile->GetFileNames().GetCount() == 1 &&
        m_pGribCtrlBar->m_bGRIBActiveFile->GetFileNames()[0] == request.file;
    std::array<bool, GribOverlaySettings::GEO_ALTITUDE> plots;
    std::copy(std::begin(m_pGribCtrlBar->m_bDataPlot),
              std::end(m_pGribCtrlBar->m_bDataPlot), plots.begin());
    // A legacy request can load a file into an already-created viewer
    // without bringing it to the front. A failed load applies no settings.
    if (!request.file.empty() && wxFileExists(request.file) &&
        !m_pGribCtrlBar->OpenFileFromJSON(message_body)) return;
    // OpenFile normally enables available layers when every layer is off.
    // Repeating a display request must respect deliberate layer choices.
    // A different file keeps the normal fallback if none of the previously
    // selected parameters are present, so the new forecast is visible.
    if (display && sameFile)
      std::copy(plots.begin(), plots.end(), m_pGribCtrlBar->m_bDataPlot);
    m_pGribCtrlBar->m_OverlaySettings.JSONToSettings(message_body);
    m_pGribCtrlBar->m_OverlaySettings.Write();
    const bool loaded = display && m_pGribCtrlBar->m_bGRIBActiveFile &&
                        m_pGribCtrlBar->m_bGRIBActiveFile->IsOK();
    if (loaded) {
      // Do not use the toolbar toggle here: repeated requests must stay on,
      // and its newest-file behavior must not replace the requested file.
      m_bShowGrib = true;
      m_pGribCtrlBar->Show();
    }
    m_pGribCtrlBar->SetDialogsStyleSizePosition(true);
    if (loaded) {
      m_pGribCtrlBar->UpdateTrackingControl();
      SetToolbarItemState(m_leftclick_tool_id, true);
      const auto* records =
          m_pGribCtrlBar->m_bGRIBActiveFile->GetRecordSetArrayPtr();
      SetCanvasContextMenuItemViz(m_MenuItem, records->GetCount() > 1);
      RequestRefresh(m_parent_window);
      wxLogMessage("xGRIB: displayed requested GRIB: %s", request.file);
    }
  }
}

bool grib_pi::LoadConfig(void) {
  wxFileConfig* pConf = (wxFileConfig*)m_pconfig;

  if (!pConf) return false;

  pConf->SetPath(_T( "/PlugIns/xGRIB" ));
  pConf->Read(_T( "LoadLastOpenFile" ), &m_bLoadLastOpenFile, 0);
  pConf->Read(_T("OpenFileOption" ), &m_bStartOptions, 1);
  pConf->Read(_T( "GRIBUseHiDef" ), &m_bGRIBUseHiDef, 0);
  pConf->Read(_T( "GRIBUseGradualColors" ), &m_bGRIBUseGradualColors, 0);
  pConf->Read(_T( "DrawBarbedArrowHead" ), &m_bDrawBarbedArrowHead, 1);
  pConf->Read(_T("ZoomToCenterAtInitExplicit"), &m_bZoomToCenterAtInitExplicit,
              false);
  if (m_bZoomToCenterAtInitExplicit)
    pConf->Read(_T("ZoomToCenterAtInit"), &m_bZoomToCenterAtInit, false);
  else {
    bool legacyZoomToCenter = false;
    pConf->Read(_T("ZoomToCenterAtInit"), &legacyZoomToCenter, false);
    m_bZoomToCenterAtInit = false;
    if (legacyZoomToCenter)
      wxLogMessage(
          "GRIB: ignoring legacy ZoomToCenterAtInit=1 without explicit "
          "preference; automatic GRIB centering is disabled.");
  }
  pConf->Read(_T( "ShowGRIBIcon" ), &m_bGRIBShowIcon, 1);
  pConf->Read(_T( "CopyFirstCumulativeRecord" ), &m_bCopyFirstCumRec, 1);
  pConf->Read(_T( "CopyMissingWaveRecord" ), &m_bCopyMissWaveRec, 1);
#ifdef __WXMSW__
  pConf->Read("GribIconsScaleFactor", &m_GribIconsScaleFactor, 1);
#endif

  m_CtrlBar_Sizexy.x = pConf->Read(_T ( "GRIBCtrlBarSizeX" ), 1400L);
  m_CtrlBar_Sizexy.y = pConf->Read(_T ( "GRIBCtrlBarSizeY" ), 800L);
  m_CtrlBarxy.x = pConf->Read(_T ( "GRIBCtrlBarPosX" ), 20L);
  m_CtrlBarxy.y = pConf->Read(_T ( "GRIBCtrlBarPosY" ), 60L);
  m_CursorDataxy.x = pConf->Read(_T ( "GRIBCursorDataPosX" ), 20L);
  m_CursorDataxy.y = pConf->Read(_T ( "GRIBCursorDataPosY" ), 170L);

  pConf->Read(_T ( "GribCursorDataDisplayStyle" ), &m_DialogStyle, 0);
  if (m_DialogStyle > 3)
    m_DialogStyle = 0;  // ensure validity of the .conf value

  return true;
}

bool grib_pi::SaveConfig(void) {
  wxFileConfig* pConf = (wxFileConfig*)m_pconfig;

  if (!pConf) return false;

  pConf->SetPath(_T( "/PlugIns/xGRIB" ));

  pConf->Write(_T ( "LoadLastOpenFile" ), m_bLoadLastOpenFile);
  pConf->Write(_T ( "OpenFileOption" ), m_bStartOptions);
  pConf->Write(_T ( "ShowGRIBIcon" ), m_bGRIBShowIcon);
  pConf->Write(_T ( "GRIBUseHiDef" ), m_bGRIBUseHiDef);
  pConf->Write(_T ( "GRIBUseGradualColors" ), m_bGRIBUseGradualColors);
  pConf->Write(_T ( "CopyFirstCumulativeRecord" ), m_bCopyFirstCumRec);
  pConf->Write(_T ( "CopyMissingWaveRecord" ), m_bCopyMissWaveRec);
  pConf->Write(_T ( "DrawBarbedArrowHead" ), m_bDrawBarbedArrowHead);
  pConf->Write(_T("ZoomToCenterAtInit"), m_bZoomToCenterAtInit);
  pConf->Write(_T("ZoomToCenterAtInitExplicit"), m_bZoomToCenterAtInitExplicit);
#ifdef __WXMSW__
  pConf->Write("GribIconsScaleFactor", m_GribIconsScaleFactor);
#endif

  pConf->Write(_T ( "GRIBCtrlBarSizeX" ), m_CtrlBar_Sizexy.x);
  pConf->Write(_T ( "GRIBCtrlBarSizeY" ), m_CtrlBar_Sizexy.y);
  pConf->Write(_T ( "GRIBCtrlBarPosX" ), m_CtrlBarxy.x);
  pConf->Write(_T ( "GRIBCtrlBarPosY" ), m_CtrlBarxy.y);
  pConf->Write(_T ( "GRIBCursorDataPosX" ), m_CursorDataxy.x);
  pConf->Write(_T ( "GRIBCursorDataPosY" ), m_CursorDataxy.y);

  return true;
}

void grib_pi::SetColorScheme(PI_ColorScheme cs) {
  if (m_pGribCtrlBar) {
    DimeWindow(m_pGribCtrlBar);
    if (m_pGRIBOverlayFactory) m_pGRIBOverlayFactory->ClearCachedLabel();
    if (m_pGribCtrlBar->pReq_Dialog) m_pGribCtrlBar->pReq_Dialog->Refresh();
    m_pGribCtrlBar->Refresh();
    // m_pGribDialog->SetDataBackGroundColor();
  }
}

void grib_pi::SendTimelineMessage(wxDateTime time) {
  if (m_bBundledGribConflict || !m_pGribCtrlBar) return;

  wxJSONValue v;
  if (time.IsValid()) {
    // EpochSeconds is the authoritative, timezone-independent protocol value.
    // Keep the split fields for compatibility with older plugin consumers.
    v["EpochSeconds"] =
        wxString::Format("%lld", static_cast<long long>(time.GetTicks()));
    v["TimeZone"] = "UTC";
    v["Day"] = time.GetDay();
    v["Month"] = time.GetMonth();
    v["Year"] = time.GetYear();
    v["Hour"] = time.GetHour();
    v["Minute"] = time.GetMinute();
    v["Second"] = time.GetSecond();
  } else {
    v["Day"] = -1;
    v["Month"] = -1;
    v["Year"] = -1;
    v["Hour"] = -1;
    v["Minute"] = -1;
    v["Second"] = -1;
  }
  wxJSONWriter w;
  wxString out;
  w.Write(v, out);
  SendPluginMessage(wxString("GRIB_TIMELINE"), out);
}

void grib_pi::SetPositionFixEx(PlugIn_Position_Fix_Ex& pfix) {
  m_boat_cog = pfix.Cog;
  m_boat_sog = pfix.Sog;
  m_boat_lat = pfix.Lat;
  m_boat_lon = pfix.Lon;
  if (pfix.FixTime != 0) {
    m_boat_time = pfix.FixTime;
  } else {
    m_boat_time = wxDateTime::Now().GetTicks();
  }
}

//----------------------------------------------------------------------------------------------------------
//          Prefrence dialog Implementation
//----------------------------------------------------------------------------------------------------------
void GribPreferencesDialog::OnStartOptionChange(wxCommandEvent& event) {
  if (m_rbStartOptions->GetSelection() == 2) {
    OCPNMessageBox_PlugIn(
        this,
        _("You have chosen to authorize interpolation.\nDon't forget that data "
          "displayed at current time will not be real but Recomputed\nThis can "
          "decrease accuracy!"),
        _("Warning!"));
  }
}

void GribPreferencesDialog::OnOKClick(wxCommandEvent& event) {
  if (g_pi) g_pi->UpdatePrefs(this);
  Close();
}

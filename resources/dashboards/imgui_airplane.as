// Built-in airplane dashboard of Rigs of Rods, drawn with DearIMGUI from AngelScript.
// Loaded by 'imgui_airplane.dashboard' (a dashboard without '.layout' file), see DashBoardManager::loadDashBoard().
// Movable by dragging the background; gear button: choose instruments, scale, reset position.
// Full panel or one of two minimal views (settings).
// Layout is in "design units", scaled by the user-adjustable factor.
// ---------------------------------------------------------------------------------------------------------------

// ---- Constants ----

const float PI_F = 3.14159265f;
const float DEG2RAD = PI_F / 180.f;
const int   MAX_ENGINES = 8;

color Col(int r, int g, int b, int a = 255) { return color(r / 255.f, g / 255.f, b / 255.f, a / 255.f); }

const color COL_RING    = Col(255, 255, 255, 70);
const color COL_TICK    = Col(242, 244, 247);
const color COL_TEXT    = Col(230, 233, 238);
const color COL_MUTED   = Col(154, 161, 171);
const color COL_ACC_DEF = Col(239, 159, 39);  // default accent (needles)
const color COL_BG_DEF  = Col(18, 20, 23);    // default background
const int   BG_PCT_DEF  = 88;                 // default background opacity [%]
const color COL_NEEDLE_DEF = Col(245, 247, 250);
const color COL_DIM     = Col(107, 118, 131); // lamps which are off, small ticks
const color COL_TRACK   = Col(42, 49, 58);     // empty part of rings and levers
const color COL_LAMP_ON = Col(63, 185, 80);
const color COL_TARGET  = Col(74, 163, 238);   // what the autopilot is set to
const color COL_BOX     = Col(13, 18, 23, 220);
const color COL_PILL    = Col(255, 255, 255, 26);
const color COL_BLUE    = Col(55, 138, 221);
const color COL_GREEN   = Col(29, 158, 117);
const color COL_RED     = Col(226, 75, 74);
const color COL_SKY     = Col(122, 166, 214);
const color COL_GROUND  = Col(138, 90, 60);
const color COL_WHITE   = Col(255, 255, 255);
const color COL_OAT     = Col(55, 138, 221, 46);

// ---- Small helpers ----

float fmin(float a, float b) { return (a < b) ? a : b; }
float fmax(float a, float b) { return (a > b) ? a : b; }
float clampf(float v, float lo, float hi) { return fmin(fmax(v, lo), hi); }
int   trunc_i(float v) { return int(v); }
int   round_i(float v) { return int(floor(v + 0.5f)); }

// ---- Settings (kept in 'imgui_dashboards.asdata') ----

const array<bool> SHOW_DEF = { true, true, true, true, true, true, true, true, true };
array<bool> g_show = SHOW_DEF; // 0..5: airspeed, altitude, vertical speed, attitude, AOA, heading; 6..8: engine RPM, pitch, torque
bool  g_show_temp = true;

const int VIEW_FULL = 0;
const int VIEW_ONE = 1;      // minimal: airspeed ring with the horizon in the middle
const int VIEW_TWO = 2;      // minimal: airspeed and altitude, small gauges beside them
const int VIEW_COUNT = 3;
int   g_view = VIEW_FULL;

const int SM_ALT = 0;        // one gauge: altitude and vertical speed
const int SM_HDG = 1;        // one gauge: heading
const int SM_LEVERS = 2;
const int SM_LAMPS = 3;
const int SM_VS = 4;         // two gauges: small ones
const int SM_ATT = 5;
const int SM_COMPASS = 6;
const int SM_TARGETS = 7;    // autopilot targets
const array<bool> SHOW_MIN_DEF = { true, true, true, true, true, true, true, true };
array<bool> g_show_min = SHOW_MIN_DEF; // minimal views, SM_*

float g_scale_mul = 1.f;
color g_col_acc = COL_ACC_DEF;
color g_col_bg = COL_BG_DEF;
color g_col_needle = COL_NEEDLE_DEF; // minimal views
int   g_bg_pct = BG_PCT_DEF;
LocalStorageClass@ g_storage;

// Per vehicle: the same keys in a section of the vehicle ('airplane_<truck file>'), marked with 'airplane_own'. Without it the
// vehicle uses the global settings (section 'common').
const string GLOBAL_SECTION = "common";
string g_veh_section = "";  // empty = no vehicle known
bool   g_per_vehicle = false;
bool   g_erase = false;     // SaveSettings() deletes the keys instead of writing them
const color UI_ACCENT = Col(63, 184, 232);
const color UI_INK = Col(11, 16, 22);

string VehicleSection()
{
    if (thisActor is null)
        return "";
    // LocalStorage cuts section names at '.' and the file format allows no brackets or spaces
    const string fname = thisActor.getTruckFileName();
    string sec = "airplane_";
    for (uint i = 0; i < fname.length(); i++)
    {
        const uint8 ch = fname[i];
        const bool ok = (ch >= 0x30 && ch <= 0x39) || (ch >= 0x41 && ch <= 0x5A) || (ch >= 0x61 && ch <= 0x7A) || ch == 0x2D;
        sec += ok ? fname.substr(i, 1) : "_";
    }
    return sec;
}

// Write a key to the current section, or delete it (g_erase)
void StInt(const string&in key, int val)     { if (g_erase) g_storage.delete(key); else g_storage.setInt(key, val); }
void StFloat(const string&in key, float val) { if (g_erase) g_storage.delete(key); else g_storage.setFloat(key, val); }
void StBool(const string&in key, bool val)   { if (g_erase) g_storage.delete(key); else g_storage.setBool(key, val); }

/// Settings as before any saving
void ResetSettings()
{
    g_show = SHOW_DEF;
    g_show_temp = true;
    g_view = VIEW_FULL;
    g_show_min = SHOW_MIN_DEF;
    g_scale_mul = 1.f;
    g_col_acc = COL_ACC_DEF;
    g_col_bg = COL_BG_DEF;
    g_bg_pct = BG_PCT_DEF;
    g_col_needle = COL_NEEDLE_DEF;
    g_snap = true;
    for (int v = 0; v < VIEW_COUNT; v++)
        ResetLayout(v);
}

/// Deletes the vehicle's own settings (the current values stay as they are)
void EraseVehicleSettings()
{
    g_per_vehicle = true; // SaveSettings() works on the vehicle's section
    g_erase = true;
    SaveSettings();
    g_storage.delete("airplane_own");
    g_erase = false;
    g_per_vehicle = false;
    g_storage.save();
}

/// 'Settings apply to' section of the settings popup
void VehicleSettings()
{
    if (g_veh_section == "")
        return;
    ImGui::Separator();
    ImGui::TextDisabled("Settings apply to");
    const float half = (ImGui::GetContentRegionAvailWidth() - 6.f) * 0.5f;
    if (!g_per_vehicle)
    {
        ImGui::Text("All vehicles");
        ImGui::PushStyleColor(ImGuiCol_Button, UI_ACCENT);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color(UI_ACCENT.r + 0.1f, UI_ACCENT.g + 0.1f, UI_ACCENT.b + 0.05f, 1.f));
        ImGui::PushStyleColor(ImGuiCol_Text, UI_INK);
        if (ImGui::Button("Save for this vehicle##savevehicle", vector2(ImGui::GetContentRegionAvailWidth(), 0.f)))
        {
            g_per_vehicle = true;
            SaveSettings();
        }
        ImGui::PopStyleColor(3);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keep the current look for this vehicle only; other vehicles keep the global settings");
    }
    else
    {
        ImGui::TextColored(UI_ACCENT, "This vehicle: " + thisActor.getTruckName());
        ImGui::TextDisabled("Changes are saved for this vehicle right away");
        if (ImGui::Button("Make global##makeglobal", vector2(half, 0.f)))
        {
            EraseVehicleSettings();
            SaveSettings(); // now to the global section
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Use these settings for all vehicles (this vehicle then follows the global settings)");
        ImGui::SameLine(0.f, 6.f);
        if (ImGui::Button("Use global settings##useglobal", vector2(half, 0.f)))
        {
            EraseVehicleSettings();
            ResetSettings();
            g_storage.changeSection(GLOBAL_SECTION);
            ReadSettings();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Delete the settings of this vehicle and use the global ones");
    }
}

/// Own file in the savegames folder (survives clearing the cache; older builds: 'imgui_dashboards' in the cache)
LocalStorageClass@ OpenStorage()
{
    return LocalStorageClass("imgui_airplane", "common", "Savegames");
}

void LoadSettings()
{
    @g_storage = OpenStorage();
    g_veh_section = VehicleSection();
    ResetSettings();
    if (!g_storage.exists("airplane_scale"))
    {
        // nothing saved yet: take over the settings from the file all dashboards shared before
        @g_storage = LocalStorageClass("imgui_dashboards");
        ReadSettings();
        g_per_vehicle = false;
        SaveSettings();
    }
    g_storage.changeSection(GLOBAL_SECTION);
    ReadSettings();
    g_per_vehicle = (g_veh_section != "") && g_storage.exists(g_veh_section + ".airplane_own");
    if (g_per_vehicle)
    {
        g_storage.changeSection(g_veh_section);
        ReadSettings(); // over the global settings
    }
}

void ReadSettings()
{
    for (uint i = 0; i < g_show.length(); i++)
    {
        if (g_storage.exists("airplane_show" + i))
            g_show[i] = g_storage.getBool("airplane_show" + i);
    }
    if (g_storage.exists("airplane_show_temp"))   g_show_temp = g_storage.getBool("airplane_show_temp");
    if (g_storage.exists("airplane_view"))        g_view = int(clampf(float(g_storage.getInt("airplane_view")), 0.f, float(VIEW_COUNT - 1)));
    for (uint i = 0; i < g_show_min.length(); i++)
    {
        if (g_storage.exists("airplane_min" + i))
            g_show_min[i] = g_storage.getBool("airplane_min" + i);
    }
    LoadLayout();
    if (g_storage.exists("airplane_scale"))       g_scale_mul = clampf(g_storage.getFloat("airplane_scale"), 0.6f, 2.f);
}

void SaveSettings()
{
    @g_storage = OpenStorage(); // read again: another vehicle with this dashboard may have saved meanwhile
    // to the vehicle's section if it has its own settings, else to the global ones
    g_storage.changeSection(g_per_vehicle ? g_veh_section : GLOBAL_SECTION);
    if (g_per_vehicle)
        StBool("airplane_own", true);
    for (uint i = 0; i < g_show.length(); i++)
        StBool("airplane_show" + i, g_show[i]);
    StBool("airplane_show_temp", g_show_temp);
    StInt("airplane_view", g_view);
    for (uint i = 0; i < g_show_min.length(); i++)
        StBool("airplane_min" + i, g_show_min[i]);
    SaveLayout();
    StFloat("airplane_scale", g_scale_mul);
    g_storage.save();
}

// ---- State ----

float g_hold_timer = 0.f;
float g_dt = 0.f;
int   g_edit_field = -1;     // autopilot value being typed in: 0 HDG, 1 ALT, 2 VS, 3 IAS; -1 none
bool  g_edit_focus = false;
bool  g_edit_was_active = false;
string g_edit_buf;
int   g_idc = 0;             // ImGui IDs of the invisible buttons, restarted every frame

// ---- Drawing in design units ----

class Ctx
{
    ImDrawList@ dl;
    vector2 o;   // window origin (screen px)
    float k;     // px per design unit

    vector2 P(float x, float y) { return vector2(o.x + x * k, o.y + y * k); }
    vector2 Pol(float cx, float cy, float r, float deg) // deg clockwise from top
    {
        const float t = deg * DEG2RAD;
        return P(cx + r * sin(t), cy - r * cos(t));
    }
    vector2 Size(const string&in s, float size)
    {
        const vector2 ts = ImGui::CalcTextSize(s);
        const float f = size * k / ImGui::GetTextLineHeight();
        return vector2(ts.x * f, ts.y * f);
    }
    void TextAt(vector2 p, const string&in s, float size, const color&in col) // centered at a screen position
    {
        const vector2 ts = Size(s, size);
        dl.AddText(vector2(p.x - ts.x * 0.5f, p.y - ts.y * 0.5f), col, s, size * k);
    }
    void Text(float cx, float cy, const string&in s, float size, const color&in col) // centered
    {
        TextAt(P(cx, cy), s, size, col);
    }
    void TextL(float x, float cy, const string&in s, float size, const color&in col) // left aligned
    {
        const vector2 ts = Size(s, size);
        const vector2 p = P(x, cy);
        dl.AddText(vector2(p.x, p.y - ts.y * 0.5f), col, s, size * k);
    }
    void TextLR(float cx, float cy, const string&in a, const string&in b, float size) // "name value", centered together
    {
        const vector2 sa = Size(a, size);
        const vector2 sb = Size(b, size);
        const vector2 p = P(cx, cy);
        const float x0 = p.x - (sa.x + sb.x) * 0.5f;
        const float y0 = p.y - sa.y * 0.5f;
        dl.AddText(vector2(x0, y0), COL_MUTED, a, size * k);
        dl.AddText(vector2(x0 + sa.x, y0), COL_WHITE, b, size * k);
    }
    void Line(float x1, float y1, float x2, float y2, const color&in col, float w)
    {
        dl.AddLine(P(x1, y1), P(x2, y2), col, w * k);
    }
    void Arc(float cx, float cy, float r, float from_deg, float to_deg, const color&in col, float w) // clockwise from top
    {
        const float a = fmin(from_deg, to_deg), b = fmax(from_deg, to_deg);
        if (b - a < 0.5f)
            return;
        dl.PathClear();
        dl.PathArcTo(P(cx, cy), r * k, (a - 90.f) * DEG2RAD, (b - 90.f) * DEG2RAD, int(fmax(6.f, (b - a) / 3.f)));
        dl.PathStroke(col, false, w * k);
    }
    void Ray(float cx, float cy, float deg, float r0, float r1, const color&in col, float w) // along the radius
    {
        dl.AddLine(Pol(cx, cy, r0, deg), Pol(cx, cy, r1, deg), col, w * k);
    }
}

Ctx c;

// Round gauge ('half' = left half disc, pivot at the right edge).
// The scale maps value -> angle (deg clockwise from top): see the 'Angle*' functions.
funcdef float AngleFunc(float);

float AngleAirspeed(float v)  { return -140.f + clampf(v, 0.f, g_asi_full) / g_asi_full * 280.f; }
float AngleAltimeter(float v) { return v * 36.f; }
float AngleVsi(float v)
{
    const float s = (v < 0.f) ? -1.f : 1.f;
    const float a = fmin(6.5f, abs(v));
    const float deg = (a <= 4.f) ? a * 12.5f : 50.f + (a - 4.f) * 10.f;
    return -90.f + s * deg;
}
float AngleAoa(float v)       { return -90.f + clampf(v, -24.f, 24.f) * 3.5f; }
float AngleRpm(float v)       { return -130.f + clampf(v, 0.f, 110.f) / 110.f * 260.f; }
float AnglePitch(float v)     { return clampf(v, -65.f, 65.f) * 2.f; }

float g_asi_full = 320.f; // full scale of the airspeed dial [kt], see AirspeedScaleKt()

void Dial(float cx, float cy, float r, bool half, AngleFunc@ f, const array<float>&in tick_vals, const array<string>&in tick_labels, float needle_val, float fs)
{
    if (half)
    {
        c.dl.PathClear();
        c.dl.PathArcTo(c.P(cx, cy), r * c.k, PI_F * 0.5f, PI_F * 1.5f, 32);
        c.dl.PathFillConvex(DialBg());
        c.dl.PathArcTo(c.P(cx, cy), r * c.k, PI_F * 0.5f, PI_F * 1.5f, 32);
        c.dl.PathStroke(COL_RING, true, 1.f);
    }
    else
    {
        c.dl.AddCircleFilled(c.P(cx, cy), r * c.k, DialBg(), 48);
        c.dl.AddCircle(c.P(cx, cy), r * c.k, COL_RING, 48, 1.f);
    }
    for (uint i = 0; i < tick_vals.length(); i++)
    {
        const float a = f(tick_vals[i]);
        c.dl.AddLine(c.Pol(cx, cy, r - 1.5f, a), c.Pol(cx, cy, r - 7.f, a), COL_TICK, 1.5f * c.k);
        if (tick_labels[i] != "")
            c.TextAt(c.Pol(cx, cy, r - 15.f, a), tick_labels[i], fs, COL_TEXT);
    }
    const float na = f(needle_val);
    c.dl.AddLine(c.Pol(cx, cy, -r * 0.1f, na), c.Pol(cx, cy, r - 10.f, na), g_col_acc, 3.f * c.k);
    c.dl.AddCircleFilled(c.P(cx, cy), 3.5f * c.k, g_col_acc, 12);
}

/// Full scale of the airspeed dial [kt], from the aircraft itself:
/// the estimated top speed at sea level (engine power or thrust against the size of the airframe; drag ~ mass^(2/3))
/// and the fastest speed reached so far, with some headroom, rounded up to a readable scale.
float g_top_speed_kt = 0.f;
float AirspeedScaleKt(float current_kt)
{
    g_top_speed_kt = fmax(g_top_speed_kt, current_kt);
    const float mass = fmax(thisActor.getTotalMass(true), 100.f);
    const float area = pow(mass, 2.f / 3.f);
    float prop_w = 0.f, jet_n = 0.f;
    const int n = thisActor.getAircraftEngineCount();
    for (int i = 0; i < n; i++)
    {
        TurbopropClass@ tp = thisActor.getTurboprop(i);
        if (tp !is null)
            prop_w += tp.getPropellerMaxPower() * 1000.f;
        TurbojetClass@ tj = thisActor.getTurbojet(i);
        if (tj !is null)
            jet_n += fmax(tj.getMaxDryThrust(), tj.getAfterburnerThrust()) * 1000.f;
    }
    // Calibrated with a Cessna 172 (120 kW, 1100 kg: ~125 kt) and jets between an airliner and a fighter
    const float v_prop = 6.f * pow(prop_w / area, 1.f / 3.f);
    const float v_jet = 18.f * sqrt(jet_n / area);
    const float est_kt = fmax(v_prop, v_jet) * 1.9438f;
    const float need = fmax(est_kt * 1.25f, g_top_speed_kt * 1.1f);
    const array<float> scales = { 120.f, 160.f, 200.f, 250.f, 320.f, 400.f, 500.f, 640.f, 800.f, 1000.f, 1250.f, 1600.f, 2000.f };
    for (uint i = 0; i < scales.length(); i++)
    {
        if (scales[i] >= need)
            return scales[i];
    }
    return scales[scales.length() - 1];
}

/// Between the numbers on the airspeed dial [kt]
float AirspeedStep()
{
    const array<float> steps = { 20.f, 25.f, 40.f, 50.f, 100.f, 200.f, 250.f, 400.f };
    for (uint i = 0; i < steps.length(); i++)
    {
        if (g_asi_full / steps[i] <= 8.f)
            return steps[i];
    }
    return steps[steps.length() - 1];
}

// ---- Clickable areas ----

bool Hit(float x, float y, float w, float h)
{
    ImGui::SetCursorScreenPos(c.P(x, y));
    ImGui::PushID(g_idc++);
    ImGui::InvisibleButton("b", vector2(w * c.k, h * c.k));
    ImGui::PopID();
    return ImGui::IsItemClicked(0);
}

/// Like Hit(), but repeats while held down
bool Repeat(float x, float y, float w, float h)
{
    ImGui::SetCursorScreenPos(c.P(x, y));
    ImGui::PushID(g_idc++);
    ImGui::InvisibleButton("b", vector2(w * c.k, h * c.k));
    ImGui::PopID();
    if (ImGui::IsItemClicked(0))
    {
        g_hold_timer = 0.35f;
        return true;
    }
    if (ImGui::IsItemActive())
    {
        g_hold_timer -= g_dt;
        if (g_hold_timer <= 0.f)
        {
            g_hold_timer = 0.08f;
            return true;
        }
    }
    return false;
}

bool Pill(float x, float w, const string&in txt, bool active, const color&in col)
{
    c.dl.AddRectFilled(c.P(x, 12.f), c.P(x + w, 28.f), active ? col : COL_PILL, 8.f * c.k);
    c.Text(x + w * 0.5f, 20.f, txt, 8.f, active ? COL_WHITE : COL_TEXT);
    return Hit(x, 12.f, w, 16.f);
}

/// Label, value, up/down arrows. Returns +1/-1 while an arrow is pressed.
int ApGroup(float lx, const string&in label, float vx, const string&in val, float ax)
{
    c.TextL(lx, 20.f, label, 9.f, COL_MUTED);
    c.TextL(vx, 20.f, val, 11.f, COL_WHITE);
    c.dl.AddTriangleFilled(c.P(ax + 4.f, 12.f), c.P(ax, 18.f), c.P(ax + 8.f, 18.f), COL_TEXT);
    c.dl.AddTriangleFilled(c.P(ax, 22.f), c.P(ax + 8.f, 22.f), c.P(ax + 4.f, 28.f), COL_TEXT);
    int res = 0;
    if (Repeat(ax - 1.f, 11.f, 10.f, 9.f)) res = 1;
    if (Repeat(ax - 1.f, 20.f, 10.f, 9.f)) res = -1;
    return res;
}

/// Click a value to type it in with the keyboard (Enter applies, Esc/click elsewhere cancels).
/// Returns true and the typed number when the user confirmed.
bool EditValue(int field, float vx, float vw, int current, int &out typed)
{
    typed = 0;
    ImGui::SetCursorScreenPos(c.P(vx - 2.f, 11.f));
    if (g_edit_field != field)
    {
        ImGui::PushID(g_idc++);
        ImGui::InvisibleButton("v", vector2((vw + 4.f) * c.k, 18.f * c.k));
        ImGui::PopID();
        // start on button release, so the mouse button is no longer held by this widget
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(0))
        {
            g_edit_field = field;
            g_edit_focus = true;
            g_edit_was_active = false;
            g_edit_buf = formatInt(current);
        }
        return false;
    }
    g_idc++; // keep the ids of the following buttons stable
    bool done = false;
    ImGui::SetCursorScreenPos(c.P(vx - 3.f, 11.f));
    ImGui::SetNextItemWidth((vw + 6.f) * c.k);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, vector2(2.f * c.k, 1.f * c.k));
    ImGui::SetWindowFontScale(11.f * c.k / ImGui::GetTextLineHeight());
    if (g_edit_focus)
        ImGui::SetKeyboardFocusHere(0); // repeated until the field really is active
    ImGui::PushID(2000 + field);
    ImGui::InputText("##edit", g_edit_buf);
    const bool active = ImGui::IsItemActive();
    if (active)
    {
        g_edit_was_active = true;
        g_edit_focus = false;
    }
    else if (g_edit_was_active)
    {
        // Enter deactivates the field: apply. Esc or a click elsewhere: cancel.
        if (inputs.isKeyDown(KC_RETURN))
        {
            typed = parseInt(g_edit_buf);
            done = true;
        }
        g_edit_field = -1;
    }
    else if (ImGui::IsMouseClicked(0) && !ImGui::IsItemHovered())
    {
        g_edit_field = -1; // never got the focus
    }
    ImGui::PopID();
    ImGui::SetWindowFontScale(1.f);
    ImGui::PopStyleVar(1);
    return done;
}

string Pad3(int v) { return formatInt(v, "0", 3); }

// ---- Main ----

void frameStep(float dt)
{
    g_dt = dt;
    if (thisActor is null || g_storage is null)
        return;
    BeamClass@ player = game.getCurrentTruck();
    if (player is null || player.getInstanceId() != thisActor.getInstanceId())
        return;
    DashBoardManagerClass@ dashboard = thisActor.getDashboardManager();
    if (dashboard is null || !dashboard.getVisible())
        return;
    const int num_nodes = thisActor.getNodeCount();
    const int n = int(fmin(float(thisActor.getAircraftEngineCount()), float(MAX_ENGINES)));
    if (n == 0 || num_nodes == 0)
        return;
    @g_ap = thisActor.getAutopilot();
    g_n = n;

    // ---- Flight data ----
    g_altitude = thisActor.getNodePosition(0).y;
    g_alt_ft = g_altitude * 3.28084f;
    g_velo = thisActor.getNodeVelocity(0);
    const float ground_speed_kt = g_velo.length() * 1.9438f;
    const float airpressure = 101325.f * pow(1.f - 0.0065f * g_altitude / 288.15f, 5.24947f);
    g_kt = ground_speed_kt * sqrt(airpressure * 0.0000120896f / 1.225f);
    g_dirv = thisActor.getDirection();
    g_hdg_value = (g_ap !is null) ? g_ap.getHeadingValue() : 0;

    ReadAttitude();

    if (g_view != VIEW_FULL)
    {
        LayoutMinimal();
        return;
    }

    // ---- Layout (design units) ----
    const float FULL_W = 120.f, HALF_W = 64.f;
    const array<float> slot_w = { FULL_W, FULL_W, HALF_W, FULL_W, HALF_W, FULL_W };
    g_elems.resize(0);
    AddEl(EL_STRIP, 8.f, 8.f, STRIP_END - 8.f, 24.f);
    float x = 8.f;
    for (int i = 0; i < 6; i++)
    {
        if (!g_show[i])
            continue;
        AddEl(EL_ASI + i, x, 36.f, slot_w[i], 162.f);
        x += slot_w[i];
    }
    g_has_dials = g_show[6] || g_show[7] || g_show[8];
    g_col_w = g_has_dials ? 62.f : 36.f;
    const float eng_x = fmax(x, STRIP_END - 4.f) + 6.f;
    AddEl(EL_ENGINES, eng_x, 4.f, g_col_w * n + 4.f, 194.f);
    const float DW = eng_x + g_col_w * n + 8.f;
    const float DH = 200.f;

    const vector2 scr = game.getDisplaySize();
    const float k = fmax(0.5f, fmin((scr.x * 0.5f / 770.f) * g_scale_mul, scr.x * 0.97f / DW));
    RunLayout(vector2((scr.x - DW * k) * 0.5f, scr.y - DH * k - 8.f), k, true);
}

// ---- Elements ----

const int EL_STRIP = 0;      // autopilot, outside temperature, settings
const int EL_ASI = 1;        // airspeed, altitude, vertical speed, attitude, AOA, HSI: EL_ASI + 0..5
const int EL_ENGINES = 7;
// Minimal views. Each view has its own ones, so each keeps its own arrangement.
const int EL_ONE = 8;        // + MIN_*
const int EL_TWO = 16;       // + MIN_*
const int EL_COUNT = 24;

const int MIN_SPEED = 0;
const int MIN_LEVERS = 1;
const int MIN_LAMPS = 2;
const int MIN_GEAR = 3;      // settings
const int MIN_ALT = 4;
const int MIN_VS = 5;
const int MIN_ATT = 6;
const int MIN_COMPASS = 7;

/// Element with the settings button (and popup)
int SettingsElement()
{
    if (g_view == VIEW_ONE)
        return EL_ONE + MIN_GEAR;
    return (g_view == VIEW_TWO) ? EL_TWO + MIN_GEAR : EL_STRIP;
}

const float STRIP_END = 630.f;

AutopilotClass@ g_ap;
int   g_n = 0;
float g_altitude = 0.f, g_alt_ft = 0.f, g_kt = 0.f, g_col_w = 62.f;
vector3 g_velo, g_dirv;
int   g_hdg_value = 0;
bool  g_has_dials = true;

/// Faces of the round instruments: a bit lighter than the background
color DialBg()
{
    return BgCol(0.045f);
}

void DrawElement(const Elem@ e)
{
    if (e.id >= EL_ONE)
        DrawMinimal(e);
    else if (e.id == EL_STRIP)
        DrawStrip();
    else if (e.id == EL_ENGINES)
    {
        for (int i = 0; i < g_n; i++)
            DrawEngine(i, e.x + g_col_w * i, g_has_dials);
    }
    else
        DrawInstrument(e.id - EL_ASI, e.x);
}

void DrawGear(float x, float y, float s, const color&in col)
{
    c.dl.AddCircle(c.P(x, y), 3.5f * s * c.k, col, 16, 1.6f * s * c.k);
    for (int i = 0; i < 8; i++)
        c.Ray(x, y, i * 45.f, 3.5f * s, 6.f * s, col, 2.f * s);
}

void DrawStrip()
{
    const float k = c.k;
    AutopilotClass@ ap = g_ap;
    const int hdg_value = g_hdg_value;
    const int alt_value = (ap !is null) ? ap.getAltitudeValue() : 1000;
    const int vs_value = (ap !is null) ? ap.getVerticalSpeedValue() : 0;
    const int ias_value = (ap !is null) ? ap.getIASValue() : 150;
    const APHeadingMode hdg_mode = (ap !is null) ? ap.getHeadingMode() : HEADING_NONE;
    const APAltitudeMode alt_mode = (ap !is null) ? ap.getAltitudeMode() : ALT_NONE;
    const bool ias_mode = (ap !is null) && ap.getIASMode();
    const bool gpws_mode = (ap !is null) && ap.getGPWSMode();

    c.dl.AddRectFilled(c.P(8.f, 8.f), c.P(STRIP_END, 32.f), COL_PILL, 12.f * k);
    int r;
    int typed = 0;
    r = ApGroup(18.f, "HDG", 40.f, Pad3(hdg_value), 64.f);
    if (ap !is null) { if (r == 1) ap.adjustHeading(1); else if (r == -1) ap.adjustHeading(-1); }
    if (EditValue(0, 40.f, 22.f, hdg_value, typed) && ap !is null)
        ap.adjustHeading(((typed % 360) + 360) % 360 - ap.getHeadingValue());
    if (Pill(82.f, 28.f, "HDG", hdg_mode == HEADING_FIXED, COL_BLUE) && ap !is null) ap.toggleHeading(HEADING_FIXED);
    if (Pill(114.f, 28.f, "WLV", hdg_mode == HEADING_WLV, COL_BLUE) && ap !is null) ap.toggleHeading(HEADING_WLV);
    if (Pill(146.f, 28.f, "NAV", hdg_mode == HEADING_NAV, COL_BLUE) && ap !is null) ap.toggleHeading(HEADING_NAV);

    r = ApGroup(186.f, "ALT", 206.f, formatInt(alt_value / 100) + "00", 240.f);
    if (ap !is null) { if (r == 1) ap.adjustAltitude(100); else if (r == -1) ap.adjustAltitude(-100); }
    if (EditValue(1, 206.f, 32.f, alt_value, typed) && ap !is null)
        ap.adjustAltitude(int(fmax(0.f, float(typed))) - ap.getAltitudeValue());
    if (Pill(256.f, 32.f, "HOLD", alt_mode == ALT_FIXED, COL_BLUE) && ap !is null) ap.toggleAltitude(ALT_FIXED);

    const string vs_text = (vs_value == 0) ? "000" : formatInt(vs_value / 100, "+") + "00";
    r = ApGroup(298.f, "VS", 312.f, vs_text, 338.f);
    if (ap !is null) { if (r == 1) ap.adjustVerticalSpeed(100); else if (r == -1) ap.adjustVerticalSpeed(-100); }
    if (EditValue(2, 312.f, 24.f, vs_value, typed) && ap !is null)
        ap.adjustVerticalSpeed(typed - ap.getVerticalSpeedValue());
    if (Pill(354.f, 24.f, "VS", alt_mode == ALT_VS, COL_BLUE) && ap !is null) ap.toggleAltitude(ALT_VS);

    r = ApGroup(388.f, "IAS", 408.f, Pad3(ias_value), 434.f);
    if (ap !is null) { if (r == 1) ap.adjustIAS(1); else if (r == -1) ap.adjustIAS(-1); }
    if (EditValue(3, 408.f, 24.f, ias_value, typed) && ap !is null)
        ap.adjustIAS(typed - ap.getIASValue());
    if (Pill(450.f, 30.f, "ATHR", ias_mode, COL_BLUE) && ap !is null) ap.toggleIAS();
    if (Pill(486.f, 32.f, "GPWS", gpws_mode, COL_GREEN) && ap !is null) ap.toggleGPWS();
    if (Pill(522.f, 32.f, "BRKS", thisActor.getParkingBrake(), COL_RED)) thisActor.parkingbrakeToggle();

    // Outside air temperature (ISA standard atmosphere, 15 C at sea level, -6.5 C per 1000 m)
    if (g_show_temp)
    {
        const float oat = 15.f - 0.0065f * fmin(g_altitude, 11000.f);
        c.dl.AddRectFilled(c.P(560.f, 12.f), c.P(608.f, 28.f), COL_OAT, 8.f * k);
        c.Text(584.f, 20.f, "OAT " + formatInt(round_i(oat)) + " C", 8.f, COL_WHITE);
    }
    // Settings gear
    {
        const float gx = 618.f, gy = 20.f;
        DrawGear(gx, gy, 1.f, COL_TEXT);
        if (Hit(gx - 9.f, gy - 9.f, 18.f, 18.f))
            ImGui::OpenPopup("AirDashSettings");
    }
}

void DrawInstrument(int which, float x)
{
    const float cy = 104.f;
    const float R = 58.f, RH = 52.f;
    const float kt = g_kt;
    // Airspeed
    if (which == 0)
    {
        const float cx = x + 120.f * 0.5f;
        g_asi_full = AirspeedScaleKt(kt);
        const float step = AirspeedStep();
        array<float> tv;
        array<string> tl;
        for (float v = 0.f; v <= g_asi_full + 0.5f; v += step)
        {
            tv.insertLast(v);
            tl.insertLast(formatInt(int(v)));
        }
        Dial(cx, cy, R, false, AngleAirspeed, tv, tl, kt, 10.f);
        Under(cx, "AIRSPEED", formatInt(int(kt)) + " kt");
    }
    // Altimeter (one revolution = 1000 ft, scale in hundreds of feet)
    else if (which == 1)
    {
        const float cx = x + 120.f * 0.5f;
        const array<float> tv = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
        const array<string> tl = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9" };
        const float a1000 = g_alt_ft - 1000.f * floor(g_alt_ft / 1000.f); // 0..1000, also below 0 ft
        Dial(cx, cy, R, false, AngleAltimeter, tv, tl, a1000 / 100.f, 10.f);
        Under(cx, "ALTITUDE x100", formatInt(int(g_alt_ft)) + " ft");
    }
    // Vertical speed (half dial, 0 at 9 o'clock, scale in 1000 ft/min)
    else if (which == 2)
    {
        const float px = x + 64.f - 6.f;
        const array<float> tv = { -6, -4, -2, 0, 2, 4, 6 };
        const array<string> tl = { "6", "4", "2", "0", "2", "4", "6" };
        const float vvi = g_velo.y * 196.85f;
        Dial(px, cy, RH, true, AngleVsi, tv, tl, vvi / 1000.f, 9.f);
        Under(px - 22.f, "VERT SPEED", formatInt(int(vvi), "+") + " fpm");
    }
    // Attitude indicator
    else if (which == 3)
    {
        DrawAttitude(x + 120.f * 0.5f, cy, R);
    }
    // AOA (half dial)
    else if (which == 4)
    {
        const float px = x + 64.f - 6.f;
        float a = thisActor.getAircraftWingAOA();
        if (kt < 10.f) a = 0.f;
        const array<float> tv = { -20, -10, 0, 10, 20 };
        const array<string> tl = { "-20", "-10", "0", "10", "20" };
        Dial(px, cy, RH, true, AngleAoa, tv, tl, a, 9.f);
        Under(px - 22.f, "AOA", formatFloat(a, "", 0, 1));
    }
    // HSI
    else if (which == 5)
    {
        DrawHsi(x + 120.f * 0.5f, cy, R, g_ap, g_hdg_value);
    }
}

/// The pause menu is open: the dashboard stays visible but must not take any clicks
bool IsSimPaused()
{
    CVarClass@ st = console.cVarFind("sim_state");
    return st !is null && st.getInt() == 2; // SimState::PAUSED
}

void DrawSettings()
{
    if (IsSimPaused())
        return;
    // the dashboard windows draw without padding - the popup gets its own
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, vector2(12.f, 10.f));
    const bool open = ImGui::BeginPopup("AirDashSettings");
    ImGui::PopStyleVar();
    if (!open)
        return;
    ImGui::TextDisabled("Airplane dashboard");
    ImGui::Separator();
    bool changed = false;
    ImGui::TextDisabled("View");
    const int view = g_view;
    if (ImGui::RadioButton("Minimal - one gauge##v1", view, VIEW_ONE)) { g_view = VIEW_ONE; changed = true; }
    if (ImGui::RadioButton("Minimal - two gauges##v2", view, VIEW_TWO)) { g_view = VIEW_TWO; changed = true; }
    if (ImGui::RadioButton("Full panel##v0", view, VIEW_FULL)) { g_view = VIEW_FULL; changed = true; }
    ImGui::Separator();
    ImGui::TextDisabled("Show");
    if (view == VIEW_FULL)
        ShowFullSettings(changed);
    else
        ShowMinimalSettings(view, changed);
    LayoutSettings(changed);
    if (changed)
    {
        SaveSettings();
        changed = false;
    }
    VehicleSettings();
    ImGui::Separator();
    ImGui::TextDisabled("Other dashboards: Settings > UI > Default airplane dashboard");
    if (changed)
        SaveSettings();
    ImGui::EndPopup();
}

void ShowMinimalSettings(int view, bool &inout changed)
{
    const array<string> names = { "Altitude and vertical speed", "Heading", "Engine levers", "Warning lights",
                                  "Vertical speed", "Attitude", "Heading (compass)", "Autopilot targets (blue)" };
    for (int i = 0; i < int(names.length()); i++)
    {
        if ((view == VIEW_TWO && i <= SM_HDG) || (view == VIEW_ONE && i >= SM_VS && i <= SM_COMPASS))
            continue; // not in this view
        bool v = g_show_min[i];
        if (ImGui::Checkbox(names[i] + "##min" + i, v)) { g_show_min[i] = v; changed = true; }
    }
}

void ShowFullSettings(bool &inout changed)
{
    const array<string> names = { "Airspeed", "Altitude", "Vertical speed", "Attitude", "AOA", "Heading (HSI)",
                                  "Engine RPM", "Engine pitch", "Engine torque" };
    for (uint i = 0; i < names.length(); i++)
    {
        bool v = g_show[i];
        if (ImGui::Checkbox(names[i] + "##show" + i, v)) { g_show[i] = v; changed = true; }
    }
    if (ImGui::Checkbox("Outside temperature##showtemp", g_show_temp)) changed = true;
}

// ---- Layout: every part is a separate element that can be moved ('Arrange' in the settings) ----

class Elem
{
    int id;
    float x, y, w, h;        // default place in design units
}

const float GRID = 10.f;     // design units
array<Elem@> g_elems;
array<float> g_off_x(EL_COUNT);   // user offset per element [design units]
array<float> g_off_y(EL_COUNT);
array<float> g_grp_x(VIEW_COUNT);   // whole view moved
array<float> g_grp_y(VIEW_COUNT);
bool  g_arrange = false;
bool  g_snap = true;
int   g_drag_el = -1;
float g_drag_x = 0.f, g_drag_y = 0.f; // unsnapped position while dragging
bool  g_save_pending = false;

void AddEl(int id, float x, float y, float w, float h)
{
    Elem e;
    e.id = id; e.x = x; e.y = y; e.w = w; e.h = h;
    g_elems.insertLast(e);
}

/// Background of the instruments/cards in the chosen colour and opacity
color BgCol(float lighten = 0.f)
{
    return color(fmin(1.f, g_col_bg.r + lighten), fmin(1.f, g_col_bg.g + lighten), fmin(1.f, g_col_bg.b + lighten), g_bg_pct / 100.f);
}

color BgBorder()
{
    return color(1.f, 1.f, 1.f, 0.14f * fmin(1.f, g_bg_pct / 50.f));
}

void LoadColor(const string&in key, color&inout col) // not "&out": that would overwrite 'col' with white when the key is missing
{
    if (g_storage.exists(key + "_r"))
        col = color(g_storage.getFloat(key + "_r"), g_storage.getFloat(key + "_g"), g_storage.getFloat(key + "_b"), 1.f);
}

void SaveColor(const string&in key, const color&in col)
{
    StFloat(key + "_r", col.r);
    StFloat(key + "_g", col.g);
    StFloat(key + "_b", col.b);
}

string GroupKey(int view)
{
    return (view == VIEW_FULL) ? "airplane_grp" : "airplane_grp" + view; // the full panel is older than the other views
}

void LoadLayout()
{
    LoadColor("airplane_col_acc", g_col_acc);
    LoadColor("airplane_col_bg", g_col_bg);
    if (g_storage.exists("airplane_bg_pct"))
        g_bg_pct = int(clampf(float(g_storage.getInt("airplane_bg_pct")), 0.f, 100.f));
    else if (g_storage.exists("airplane_transparent") && g_storage.getBool("airplane_transparent"))
        g_bg_pct = 0; // older setting
    if (g_storage.exists("airplane_snap")) g_snap = g_storage.getBool("airplane_snap");
    LoadColor("airplane_col_needle", g_col_needle);
    for (int v = 0; v < VIEW_COUNT; v++)
    {
        const string key = GroupKey(v);
        if (g_storage.exists(key + "_x")) { g_grp_x[v] = g_storage.getFloat(key + "_x"); g_grp_y[v] = g_storage.getFloat(key + "_y"); }
    }
    for (int e = 0; e < EL_COUNT; e++)
    {
        const string key = "airplane_off" + e;
        if (g_storage.exists(key + "_x")) { g_off_x[e] = g_storage.getFloat(key + "_x"); g_off_y[e] = g_storage.getFloat(key + "_y"); }
    }
}

void SaveLayout()
{
    SaveColor("airplane_col_acc", g_col_acc);
    SaveColor("airplane_col_bg", g_col_bg);
    StInt("airplane_bg_pct", g_bg_pct);
    StBool("airplane_snap", g_snap);
    SaveColor("airplane_col_needle", g_col_needle);
    for (int v = 0; v < VIEW_COUNT; v++)
    {
        StFloat(GroupKey(v) + "_x", g_grp_x[v]);
        StFloat(GroupKey(v) + "_y", g_grp_y[v]);
    }
    for (int e = 0; e < EL_COUNT; e++)
    {
        const string key = "airplane_off" + e;
        // per vehicle all of them: a part at its default place must not take the global offset
        if (g_per_vehicle || g_off_x[e] != 0.f || g_off_y[e] != 0.f || g_storage.exists(key + "_x"))
        {
            StFloat(key + "_x", g_off_x[e]);
            StFloat(key + "_y", g_off_y[e]);
        }
    }
}

/// Back to the default arrangement of the view
void ResetLayout(int view)
{
    const array<int> first = { 0, EL_ONE, EL_TWO, EL_COUNT };
    for (int e = first[view]; e < first[view + 1]; e++)
    {
        g_off_x[e] = 0.f;
        g_off_y[e] = 0.f;
    }
    g_grp_x[view] = 0.f;
    g_grp_y[view] = 0.f;
}

/// Draws all elements, each in its own window. 'base' = screen position of the layout origin.
void RunLayout(vector2 base, float k, bool element_bg)
{
    const vector2 scr = game.getDisplaySize();
    const int view = g_view; // the settings may change it below
    const int settings_element = SettingsElement();
    const float pad = g_arrange ? 3.f : 1.f; // room for the frame (and for the edges: the window snaps to whole pixels)
    base = base + vector2(g_grp_x[view] * k, g_grp_y[view] * k);

    // Keep the dashboard on the screen as one block: parts kept there one by one would pile up at the edge
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (uint n = 0; n < g_elems.length(); n++)
    {
        const Elem@ e = g_elems[n];
        x0 = fmin(x0, e.x + g_off_x[e.id] - pad); x1 = fmax(x1, e.x + g_off_x[e.id] + e.w + pad);
        y0 = fmin(y0, e.y + g_off_y[e.id] - pad); y1 = fmax(y1, e.y + g_off_y[e.id] + e.h + pad);
    }
    const float left = base.x + x0 * k, top = base.y + y0 * k;
    const float dx = clampf(left, 0.f, fmax(0.f, scr.x - (x1 - x0) * k)) - left;
    const float dy = clampf(top, 0.f, fmax(0.f, scr.y - (y1 - y0) * k)) - top;
    base = base + vector2(dx, dy);
    g_grp_x[view] += dx / k; g_grp_y[view] += dy / k; // dragging back reacts at once

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, vector2(0.f, 0.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color(0.f, 0.f, 0.f, 0.f));
    int flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
        | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse
        | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing
        | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav;
    if (IsSimPaused())
        flags |= ImGuiWindowFlags_NoInputs;
    vector2 done_pos(scr.x * 0.5f, 8.f); // 'Done' button while arranging: above (or below) the settings element
    float done_bottom = 8.f;
    for (uint n = 0; n < g_elems.length(); n++)
    {
        Elem@ e = g_elems[n];
        const float ox = g_off_x[e.id], oy = g_off_y[e.id];
        const float cx = base.x + (e.x + ox - pad) * k, cy = base.y + (e.y + oy - pad) * k;
        const float sw = (e.w + 2.f * pad) * k, sh = (e.h + 2.f * pad) * k;
        if (e.id == settings_element)
        {
            done_pos = vector2(cx + sw, cy);
            done_bottom = cy + sh;
        }
        ImGui::SetNextWindowPos(vector2(cx, cy), ImGuiCond_Always);
        ImGui::SetNextWindowSize(vector2(sw, sh));
        bool window_open = true;
        // The one with the settings has the same name in all views: the popup stays open when the view changes
        if (ImGui::Begin("AirDashboard##" + (e.id == settings_element ? "settings" : "" + e.id), window_open, flags))
        {
            @c.dl = ImGui::GetWindowDrawList();
            c.o = vector2(base.x + ox * k, base.y + oy * k); // layout coordinates -> screen
            c.k = k;
            g_idc = 0;
            bool active;
            if (element_bg)
            {
                c.dl.AddRectFilled(c.P(e.x, e.y), c.P(e.x + e.w, e.y + e.h), BgCol(), 8.f * k);
                c.dl.AddRect(c.P(e.x, e.y), c.P(e.x + e.w, e.y + e.h), BgBorder(), 8.f * k, 15, 1.f);
            }
            if (g_arrange)
            {
                // the frame is submitted first, so it takes the clicks instead of the buttons
                LayoutArea(e.x - pad, e.y - pad, e.w + 2.f * pad, e.h + 2.f * pad, active);
                const bool hov = ImGui::IsItemHovered() || active;
                if (ImGui::IsItemClicked(1)) // right click ends arranging
                {
                    g_arrange = false;
                    g_drag_el = 99; // saves
                }
                DrawElement(e);
                DashedRect(e.x - pad + 1.f, e.y - pad + 1.f, e.w + 2.f * pad - 2.f, e.h + 2.f * pad - 2.f, hov ? COL_WHITE_FW : g_col_acc);
                if (active && ImGui::IsMouseDragging(0, 1.f))
                {
                    if (g_drag_el != e.id) { g_drag_el = e.id; g_drag_x = g_off_x[e.id]; g_drag_y = g_off_y[e.id]; }
                    const vector2 d = ImGui::GetMouseDragDelta(0, 1.f);
                    ImGui::ResetMouseDragDelta(0);
                    g_drag_x += d.x / k; g_drag_y += d.y / k;
                    g_off_x[e.id] = g_snap ? round_i(g_drag_x / GRID) * GRID : g_drag_x;
                    g_off_y[e.id] = g_snap ? round_i(g_drag_y / GRID) * GRID : g_drag_y;
                }
            }
            else
            {
                DrawElement(e);
                // dragging a free spot moves the whole dashboard (submitted last, so the buttons keep their clicks)
                LayoutArea(e.x, e.y, e.w, e.h, active);
                if (active && ImGui::IsMouseDragging(0, 1.f))
                {
                    const vector2 d = ImGui::GetMouseDragDelta(0, 1.f);
                    ImGui::ResetMouseDragDelta(0);
                    g_grp_x[view] += d.x / k; g_grp_y[view] += d.y / k;
                    g_drag_el = 99;
                }
            }
            if (e.id == settings_element)
                DrawSettings();
        }
        ImGui::End();
    }
    if (g_arrange)
        DoneButton(done_pos, done_bottom, k);
    ImGui::PopStyleColor(1);
    ImGui::PopStyleVar(2);
    if ((g_drag_el >= 0 || g_save_pending) && !ImGui::IsMouseDown(0))
    {
        g_drag_el = -1;
        g_save_pending = false;
        SaveSettings();
    }
}

bool LayoutArea(float x, float y, float w, float h, bool &out active)
{
    ImGui::SetCursorScreenPos(c.P(x, y));
    ImGui::PushID(g_idc++);
    ImGui::InvisibleButton("la", vector2(fmax(1.f, w * c.k), fmax(1.f, h * c.k)));
    ImGui::PopID();
    active = ImGui::IsItemActive();
    return ImGui::IsItemClicked(0);
}

const color COL_WHITE_FW = color(1.f, 1.f, 1.f, 1.f);

void DashedRect(float x, float y, float w, float h, const color&in col)
{
    const float dash = 6.f, gap = 4.f;
    for (float t = 0.f; t < w; t += dash + gap)
    {
        c.Line(x + t, y, x + fmin(t + dash, w), y, col, 1.5f);
        c.Line(x + t, y + h, x + fmin(t + dash, w), y + h, col, 1.5f);
    }
    for (float t = 0.f; t < h; t += dash + gap)
    {
        c.Line(x, y + t, x, y + fmin(t + dash, h), col, 1.5f);
        c.Line(x + w, y + t, x + w, y + fmin(t + dash, h), col, 1.5f);
    }
}

/// While arranging: 'Done' button (right aligned at pos, above it), ends the arrange mode
void DoneButton(const vector2&in pos, float bottom, float k)
{
    const string label = "Done";
    const float w = c.Size(label, 10.f).x / k + 24.f, h = 24.f;
    const float wx = clampf(pos.x - w * k, 0.f, game.getDisplaySize().x - w * k);
    float wy = pos.y - (h + 6.f) * k;
    if (wy < 0.f)
        wy = bottom + 6.f * k; // no room above: below the settings element
    ImGui::SetNextWindowPos(vector2(wx, wy), ImGuiCond_Always);
    ImGui::SetNextWindowSize(vector2(w * k, h * k));
    int flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar
        | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav;
    if (IsSimPaused())
        flags |= ImGuiWindowFlags_NoInputs;
    bool window_open = true;
    if (ImGui::Begin("AirDashboard##done", window_open, flags))
    {
        @c.dl = ImGui::GetWindowDrawList();
        c.o = ImGui::GetWindowPos();
        c.k = k;
        g_idc = 0;
        bool active;
        const bool clicked = LayoutArea(0.f, 0.f, w, h, active);
        const bool hov = ImGui::IsItemHovered();
        c.dl.AddRectFilled(c.P(0.f, 0.f), c.P(w, h), hov ? COL_WHITE_FW : g_col_acc, 4.f * k);
        c.Text(w * 0.5f, h * 0.5f, label, 10.f, color(0.04f, 0.06f, 0.09f, 1.f));
        if (hov)
            ImGui::SetTooltip("End arranging (or right click a part)");
        if (clicked)
        {
            g_arrange = false;
            SaveSettings();
        }
    }
    ImGui::End();
}

/// Settings: colours, background, arrangement
void LayoutSettings(bool &inout changed)
{
    ImGui::Separator();
    ImGui::TextDisabled("Colours");
    ImGui::SetNextItemWidth(200.f);
    if (ImGui::ColorEdit3((g_view == VIEW_FULL ? "Accent (needles)" : "Accent (ring, levers)") + "##colacc", g_col_acc)) g_save_pending = true; // saved after the mouse is released
    ImGui::SetNextItemWidth(200.f);
    if (g_view != VIEW_FULL && ImGui::ColorEdit3("Needles##colneedle", g_col_needle)) g_save_pending = true;
    ImGui::SetNextItemWidth(200.f);
    if (ImGui::ColorEdit3("Background##colbg", g_col_bg)) g_save_pending = true;
    ImGui::SetNextItemWidth(160.f);
    if (ImGui::SliderInt("Background opacity %##bgpct", g_bg_pct, 0, 100)) g_save_pending = true;
    if (ImGui::Button("Reset colours##colreset"))
    {
        g_col_acc = COL_ACC_DEF;
        g_col_bg = COL_BG_DEF;
        g_col_needle = COL_NEEDLE_DEF;
        g_bg_pct = BG_PCT_DEF;
        changed = true;
    }
    ImGui::Separator();
    ImGui::TextDisabled("Size and position");
    ImGui::SetNextItemWidth(160.f);
    if (ImGui::SliderFloat("Size##size", g_scale_mul, 0.6f, 2.0f, "%.2f")) changed = true;
    const float half = (ImGui::GetContentRegionAvailWidth() - 6.f) * 0.5f;
    if (ImGui::Button((g_arrange ? "Done" : "Arrange") + "##arrange", vector2(half, 0.f)))
    {
        g_arrange = !g_arrange;
        changed = true;
    }
    ImGui::SameLine(0.f, 6.f);
    if (ImGui::Button("Reset arrangement##resetlayout", vector2(half, 0.f)))
    {
        ResetLayout(g_view);
        changed = true;
    }
    if (g_arrange)
    {
        if (ImGui::Checkbox("Snap to grid##snap", g_snap)) changed = true;
        ImGui::TextDisabled("Drag the framed parts with the mouse; 'Done' or a right click ends it");
    }
}

void Under(float cx, const string&in name, const string&in value)
{
    c.Text(cx, 177.f, name, 8.f, COL_MUTED);
    c.Text(cx, 191.f, value, 11.f, COL_WHITE);
}

// Point of the attitude indicator, rotated by the roll angle
float g_att_cx, g_att_cy, g_att_cr, g_att_sr;
vector2 Rot(float px, float py)
{
    return c.P(g_att_cx + px * g_att_cr - py * g_att_sr, g_att_cy + px * g_att_sr + py * g_att_cr);
}

float g_pitch_deg = 0.f, g_roll_deg = 0.f;

void ReadAttitude()
{
    const int pos_node = thisActor.getCameraPosNode(0);
    const int roll_node = thisActor.getCameraRollNode(0);
    vector3 rollv = thisActor.getNodePosition(pos_node) - thisActor.getNodePosition(roll_node);
    rollv.normalise();
    const vector3 upv = g_dirv.crossProduct(rollv * -1.f);
    g_pitch_deg = asin(clampf(g_dirv.y, -1.f, 1.f)) / DEG2RAD;
    g_roll_deg = atan2(rollv.y, upv.y) / DEG2RAD; // both get smaller with the pitch, so the angle stays right in a steep climb
}

/// Sky, ground, pitch ladder and roll pointer. 'ar' = radius, 'ppd' = design units per degree of pitch, 's' = size of the marks
void DrawHorizon(float cx, float cy, float ar, float ppd, float s, int ladder_deg, bool ladder_numbers)
{
    const float k = c.k;
    const int segments = (ar > 50.f) ? 96 : 48;
    g_att_cx = cx; g_att_cy = cy; g_att_cr = cos(g_roll_deg * DEG2RAD); g_att_sr = sin(g_roll_deg * DEG2RAD);
    const float d = clampf(g_pitch_deg * ppd, -ar * 1.5f, ar * 1.5f);
    c.dl.AddCircleFilled(c.P(cx, cy), ar * k, COL_SKY, segments);
    if (d <= -ar)
    {
        c.dl.AddCircleFilled(c.P(cx, cy), ar * k, COL_GROUND, segments);
    }
    else if (d < ar)
    {
        const float phi = acos(d / ar);
        const int steps = segments / 2 + 4;
        c.dl.PathClear();
        for (int i = 0; i <= steps; i++)
        {
            const float tt = phi - 2.f * phi * i / steps; // clockwise on screen
            c.dl.PathLineTo(Rot(ar * sin(tt), ar * cos(tt)));
        }
        c.dl.PathFillConvex(COL_GROUND);
    }
    // pitch ladder with degree numbers
    for (int deg = -ladder_deg; deg <= ladder_deg; deg += 10)
    {
        const float y = d - deg * ppd;
        if (deg == 0 || abs(y) > ar - 7.f * s) continue;
        const bool major = (deg % 20 == 0);
        const float hw = (major ? 12.f : 6.f) * s;
        c.dl.AddLine(Rot(-hw, y), Rot(hw, y), COL_WHITE, 1.2f * k);
        if (major && ladder_numbers)
        {
            const string text = formatInt(int(abs(deg)));
            c.TextAt(Rot(-hw - 8.f * s, y), text, 8.f * s, COL_WHITE);
            c.TextAt(Rot(hw + 8.f * s, y), text, 8.f * s, COL_WHITE);
        }
    }
    if (abs(d) < ar)
    {
        const float half = sqrt(ar * ar - d * d); // to the edge of the disc
        c.dl.AddLine(Rot(-half, d), Rot(half, d), COL_WHITE, 1.3f * k);
    }
    // roll pointer (moves with the horizon)
    c.dl.AddTriangleFilled(Rot(0.f, -ar + 1.f), Rot(-3.f * s, -ar + 1.f + 7.f * s), Rot(3.f * s, -ar + 1.f + 7.f * s), COL_WHITE);
}

/// Fixed aircraft reference
void DrawAircraftMark(float cx, float cy, float s)
{
    c.Line(cx - 36.f * s, cy, cx - 11.f * s, cy, g_col_acc, 3.f * s);
    c.Line(cx + 11.f * s, cy, cx + 36.f * s, cy, g_col_acc, 3.f * s);
    c.dl.AddCircleFilled(c.P(cx, cy), 3.f * s * c.k, g_col_acc, 16);
}

void DrawAttitude(float cx, float cy, float R)
{
    const float k = c.k;
    c.dl.AddCircleFilled(c.P(cx, cy), R * k, DialBg(), 48);
    DrawHorizon(cx, cy, R - 8.f, 1.1f, 1.f, 40, true);
    // roll scale on the outer ring (fixed): 0, 30, 60
    c.dl.AddCircle(c.P(cx, cy), R * k, COL_RING, 48, 1.f);
    const array<float> roll_marks = { -60.f, -30.f, 0.f, 30.f, 60.f };
    for (uint i = 0; i < roll_marks.length(); i++)
    {
        c.dl.AddLine(c.Pol(cx, cy, R - 1.f, roll_marks[i]), c.Pol(cx, cy, R - 6.f, roll_marks[i]), COL_TICK, 1.3f * k);
        if (roll_marks[i] != 0.f)
            c.TextAt(c.Pol(cx, cy, R + 7.f, roll_marks[i]), formatInt(int(abs(roll_marks[i]))), 7.f, COL_MUTED);
    }
    c.dl.AddTriangleFilled(c.P(cx, cy - R + 1.f), c.P(cx - 3.f, cy - R - 5.f), c.P(cx + 3.f, cy - R - 5.f), g_col_acc);
    DrawAircraftMark(cx, cy, 1.f);
    Under(cx, "ATTITUDE", "P " + formatInt(int(g_pitch_deg), "+") + "  R " + formatInt(int(g_roll_deg), "+"));
}

float Heading() // degrees, -180..180
{
    return atan2(g_dirv.x, -g_dirv.z) / DEG2RAD;
}

string HeadingText()
{
    const float h = Heading() + 360.f;
    return Pad3(int(h - 360.f * floor(h / 360.f)));
}

void DrawHsi(float cx, float cy, float R, AutopilotClass@ ap, int hdg_value)
{
    const float k = c.k;
    const float hdg = Heading();
    c.dl.AddCircleFilled(c.P(cx, cy), R * k, DialBg(), 48);
    c.dl.AddCircle(c.P(cx, cy), R * k, COL_RING, 48, 1.f);
    const array<string> names = { "N", "3", "6", "E", "12", "15", "S", "21", "24", "W", "30", "33" };
    for (int i = 0; i < 12; i++)
    {
        const float a = i * 30.f - hdg;
        c.dl.AddLine(c.Pol(cx, cy, R - 1.5f, a), c.Pol(cx, cy, R - 7.f, a), COL_TICK, 1.5f * k);
        c.TextAt(c.Pol(cx, cy, R - 15.f, a), names[i], 10.f, (i % 3 == 0) ? g_col_acc : COL_TEXT);
    }
    const float ba = float(hdg_value) - hdg;
    c.dl.AddTriangleFilled(c.Pol(cx, cy, R - 1.f, ba), c.Pol(cx, cy, R - 9.f, ba - 6.f), c.Pol(cx, cy, R - 9.f, ba + 6.f), COL_BLUE);
    c.dl.AddTriangleFilled(c.P(cx, cy - 18.f), c.P(cx - 5.f, cy - 6.f), c.P(cx + 5.f, cy - 6.f), g_col_acc);
    c.Line(cx, cy - 6.f, cx, cy + 18.f, COL_TICK, 2.f);
    if (ap !is null && ap.isILSAvailable())
    {
        const float hd = clampf(ap.getHorizontalApproachDeviation(), -15.f, 15.f) / 15.f * 28.f;
        const float vd = clampf(ap.getVerticalApproachDeviation(), -15.f, 15.f) / 15.f * 28.f;
        c.Line(cx + hd, cy - 28.f, cx + hd, cy + 28.f, COL_GREEN, 1.5f);
        c.Line(cx - 28.f, cy + vd, cx + 28.f, cy + vd, COL_GREEN, 1.5f);
    }
    Under(cx, "HEADING", HeadingText());
}

/// Dragging a throttle lever; 'ty' and 'th' = top and height of its track (handle: 8 units)
void ThrottleArea(AircraftEngineClass@ ae, int i, float x, float w, float ty, float th)
{
    ImGui::SetCursorScreenPos(c.P(x, ty - 4.f));
    ImGui::PushID(1000 + i);
    ImGui::InvisibleButton("thr", vector2(w * c.k, (th + 8.f) * c.k));
    ImGui::PopID();
    if (ImGui::IsItemActive())
    {
        const float v = 1.f - ((ImGui::GetMousePos().y - c.P(0.f, ty).y - 4.f * c.k) / ((th - 8.f) * c.k));
        ae.setThrottle(clampf(v, 0.f, 1.f));
    }
}

void DrawEngine(int i, float x0, bool has_dials)
{
    const float k = c.k;
    AircraftEngineClass@ ae = thisActor.getAircraftEngine(i);
    if (ae is null)
        return;
    TurbopropClass@ tp = thisActor.getTurboprop(i);
    const bool is_prop = (tp !is null);
    const float ex = x0 + 22.f;
    const array<float> t_rpm = { 0, 60, 110 };
    const array<string> l_rpm = { "0", "60", "110" };
    int row = 0;
    if (g_show[6])
    {
        const float ey = 30.f + 58.f * row++;
        const float rpm = ae.getRPMPercent();
        Dial(ex, ey, 22.f, false, AngleRpm, t_rpm, l_rpm, rpm, 7.f);
        c.TextLR(ex, ey + 32.f, "RPM ", formatInt(int(rpm)) + "%", 8.f);
    }
    if (is_prop && g_show[7])
    {
        const float ey = 30.f + 58.f * row++;
        const array<float> t_p = { -60, 0, 60 };
        const array<string> l_p = { "-", "0", "+" };
        const float pitch = tp.getPropellerPitch();
        Dial(ex, ey, 22.f, false, AnglePitch, t_p, l_p, pitch, 7.f);
        c.TextLR(ex, ey + 32.f, "PITCH ", formatInt(int(pitch)), 8.f);
    }
    if (is_prop && g_show[8])
    {
        const float ey = 30.f + 58.f * row++;
        const float max_torque = tp.getPropellerMaxTorque();
        const float torque = (max_torque != 0.f) ? 100.f * tp.getPropellerIndicatedTorque() / max_torque : 0.f;
        Dial(ex, ey, 22.f, false, AngleRpm, t_rpm, l_rpm, torque, 7.f);
        c.TextLR(ex, ey + 32.f, "TORQ ", formatInt(int(torque)) + "%", 8.f);
    }
    // Throttle lever
    const float tx = x0 + (has_dials ? 50.f : 14.f), ty = 12.f, th = 160.f;
    c.dl.AddRectFilled(c.P(tx, ty), c.P(tx + 8.f, ty + th), COL_PILL, 4.f * k);
    const float thr = clampf(ae.getThrottle(), 0.f, 1.f);
    const float hy = ty + (1.f - thr) * (th - 8.f);
    c.dl.AddRectFilled(c.P(tx - 3.f, hy), c.P(tx + 11.f, hy + 8.f), g_col_acc, 2.f * k);
    ThrottleArea(ae, i, tx - 6.f, 20.f, ty, th);
    // Start button, centered under the lever (turns red with FIRE on engine failure)
    const float px0 = tx + 4.f - 14.f;
    const bool failed = ae.isFailed();
    const bool ignition = ae.getIgnition();
    c.dl.AddRectFilled(c.P(px0, 183.f), c.P(px0 + 28.f, 195.f), failed ? COL_RED : (ignition ? COL_GREEN : COL_PILL), 6.f * k);
    c.Text(px0 + 14.f, 189.f, failed ? "FIRE" : (ignition ? "ON" : "OFF"), 8.f, COL_WHITE);
    if (Hit(px0, 183.f, 28.f, 12.f))
        ae.flipStart();
}

// ---- Minimal views (same design units as the car dashboard) ----

const float MIN_R = 120.f;       // airspeed
const float MIN_ALT_R = 105.f;
const float MIN_SMALL_R = 42.f;
const float MIN_LEVER_H = 112.f;
const float MIN_LAMP_H = 33.f;
const float MIN_LAMP_W = 287.f;
const float MIN_GAP = 8.f;

float LeversWidth()
{
    return fmax(39.f, 19.5f * g_n);
}

void LayoutMinimal()
{
    g_asi_full = AirspeedScaleKt(g_kt);
    const bool two = (g_view == VIEW_TWO);
    const int first = two ? EL_TWO : EL_ONE;
    const float speed_w = 2.f * MIN_R, alt_w = 2.f * MIN_ALT_R, small_w = 2.f * MIN_SMALL_R;
    const bool small_column = two && (g_show_min[SM_VS] || g_show_min[SM_ATT] || g_show_min[SM_COMPASS]);

    float W = MIN_GAP + speed_w + MIN_GAP;
    if (g_show_min[SM_LEVERS]) W += LeversWidth() + MIN_GAP;
    if (two)                   W += alt_w + MIN_GAP;
    if (small_column)          W += small_w + MIN_GAP;
    if (g_show_min[SM_LAMPS])  W = fmax(W, MIN_LAMP_W + 2.f * MIN_GAP);
    const float lamps_h = g_show_min[SM_LAMPS] ? MIN_LAMP_H + MIN_GAP : 0.f;
    const float H = MIN_GAP + 24.f + 6.f + speed_w + lamps_h + MIN_GAP;
    const float bottom = H - MIN_GAP - lamps_h; // of the gauges

    // from the right to the left
    g_elems.resize(0);
    float x = W - MIN_GAP - speed_w;
    AddEl(first + MIN_GEAR, W - MIN_GAP - 24.f, MIN_GAP, 24.f, 24.f);
    AddEl(first + MIN_SPEED, x, bottom - speed_w, speed_w, speed_w);
    if (g_show_min[SM_LAMPS])
        AddEl(first + MIN_LAMPS, W - MIN_GAP - MIN_LAMP_W, H - MIN_GAP - MIN_LAMP_H, MIN_LAMP_W, MIN_LAMP_H);
    if (g_show_min[SM_LEVERS])
    {
        x -= MIN_GAP + LeversWidth();
        AddEl(first + MIN_LEVERS, x, bottom - MIN_LEVER_H, LeversWidth(), MIN_LEVER_H);
    }
    if (two)
    {
        x -= MIN_GAP + alt_w;
        AddEl(first + MIN_ALT, x, bottom - alt_w, alt_w, alt_w);
        x -= MIN_GAP + small_w;
        float y = bottom - small_w;
        const array<int> shown = { SM_COMPASS, SM_ATT, SM_VS };
        const array<int> elements = { MIN_COMPASS, MIN_ATT, MIN_VS };
        for (uint i = 0; i < shown.length(); i++)
        {
            if (!g_show_min[shown[i]])
                continue;
            AddEl(first + elements[i], x, y, small_w, small_w);
            y -= small_w + 6.f;
        }
    }

    const vector2 scr = game.getDisplaySize();
    const float k = fmax(0.4f, fmin(scr.y / 1300.f * g_scale_mul, scr.x * 0.98f / W));
    RunLayout(vector2(scr.x - W * k - 8.f, scr.y - H * k - 8.f), k, false);
}

void DrawMinimal(const Elem@ e)
{
    const int part = (e.id >= EL_TWO) ? e.id - EL_TWO : e.id - EL_ONE;
    const float cx = e.x + e.w * 0.5f, cy = e.y + e.h * 0.5f;
    if (part == MIN_SPEED)
        DrawMinSpeed(cx, cy, e.id < EL_TWO);
    else if (part == MIN_ALT)
        DrawMinAltitude(cx, cy);
    else if (part == MIN_VS)
        DrawMinVerticalSpeed(cx, cy);
    else if (part == MIN_ATT)
        DrawMinAttitude(cx, cy);
    else if (part == MIN_COMPASS)
        DrawMinCompass(cx, cy);
    else if (part == MIN_LEVERS)
        DrawMinLevers(e);
    else if (part == MIN_LAMPS)
        DrawMinLamps(e);
    else if (part == MIN_GEAR)
    {
        MinCard(e.x, e.y, e.w, e.h, 6.f);
        DrawGear(cx, cy, 1.1f, g_col_acc);
        if (Hit(e.x, e.y, e.w, e.h))
            ImGui::OpenPopup("AirDashSettings");
    }
}

void MinFace(float cx, float cy, float r)
{
    c.dl.AddCircleFilled(c.P(cx, cy), r * c.k, BgCol(), 96);
    c.dl.AddCircle(c.P(cx, cy), (r - 0.5f) * c.k, BgBorder(), 96, 1.f);
}

void MinCard(float x, float y, float w, float h, float rounding)
{
    c.dl.AddRectFilled(c.P(x, y), c.P(x + w, y + h), BgCol(), rounding * c.k);
    c.dl.AddRect(c.P(x, y), c.P(x + w, y + h), BgBorder(), rounding * c.k, 15, 1.f);
}

void MinTick(float cx, float cy, float r, float deg, bool major)
{
    c.Ray(cx, cy, deg, r * (major ? 0.83f : 0.87f), r * 0.91f, major ? COL_TICK : COL_DIM, major ? 2.2f : 1.2f);
}

/// Needle: only at the rim, so it never covers the numbers
void MinNeedle(float cx, float cy, float r, float deg)
{
    c.Ray(cx, cy, deg, r * 0.84f, r * 0.97f, g_col_needle, 4.6f);
}

/// Blue mark at the rim: what the autopilot is set to
void MinTarget(float cx, float cy, float r, float deg, float size)
{
    const float half = size * 0.55f / r / DEG2RAD;
    c.dl.AddTriangleFilled(c.Pol(cx, cy, r - size, deg), c.Pol(cx, cy, r, deg - half), c.Pol(cx, cy, r, deg + half), COL_TARGET);
}

/// 2450 -> "2,450"
string Thousands(int v)
{
    const string s = formatInt((v < 0) ? -v : v);
    const string sign = (v < 0) ? "-" : "";
    if (s.length() <= 3)
        return sign + s;
    return sign + s.substr(0, s.length() - 3) + "," + s.substr(s.length() - 3, 3);
}

int VerticalSpeedFpm()
{
    return round_i(g_velo.y * 19.685f) * 10; // tens: the last digit would never stand still
}

/// Text parts next to each other, centered together
void TextRow(float cx, float cy, const string&in a, float size_a, const string&in b, float size_b, float gap)
{
    const float wa = c.Size(a, size_a).x / c.k, wb = c.Size(b, size_b).x / c.k;
    const float x = cx - (wa + gap + wb) * 0.5f;
    c.TextL(x, cy, a, size_a, COL_WHITE);
    c.TextL(x + wa + gap, cy + (size_a - size_b) * 0.3f, b, size_b, COL_TICK);
}

float AngleMinSpeed(float kt)
{
    return -135.f + clampf(kt, 0.f, g_asi_full) / g_asi_full * 270.f;
}

void DrawMinSpeed(float cx, float cy, bool with_horizon)
{
    const float R = MIN_R;
    MinFace(cx, cy, R);
    c.Arc(cx, cy, R * 0.94f, -135.f, 135.f, COL_TRACK, 4.8f);
    c.Arc(cx, cy, R * 0.94f, -135.f, AngleMinSpeed(g_kt), g_col_acc, 4.8f);
    const float step = AirspeedStep();
    const float label_size = (g_asi_full >= 1000.f) ? 13.f : 15.5f;
    for (int i = 0; i * step / 5.f <= g_asi_full + 0.5f; i++)
    {
        const float a = AngleMinSpeed(i * step / 5.f);
        MinTick(cx, cy, R, a, i % 5 == 0);
        if (i % 5 == 0)
            c.TextAt(c.Pol(cx, cy, R * 0.685f, a), formatInt(int(i * step / 5.f)), label_size, COL_TICK);
    }
    if (g_show_min[SM_TARGETS] && g_ap !is null && g_ap.getIASMode())
        MinTarget(cx, cy, R * 0.97f, AngleMinSpeed(g_ap.getIASValue()), 9.f);
    MinNeedle(cx, cy, R, AngleMinSpeed(g_kt));

    const string speed = formatInt(int(g_kt));
    if (!with_horizon)
    {
        c.Text(cx, cy - 33.f, "AIRSPEED", 9.5f, COL_MUTED);
        c.Text(cx, cy, speed, 43.f, COL_WHITE);
        c.Text(cx, cy + 28.f, "kt", 13.f, COL_MUTED);
        const float aoa = (g_kt < 10.f) ? 0.f : thisActor.getAircraftWingAOA();
        c.Text(cx, cy + 74.f, "AOA", 9.5f, COL_MUTED);
        c.Text(cx, cy + 90.f, formatFloat(aoa, "", 0, 1), 15.5f, COL_TICK);
        return;
    }

    DrawHorizon(cx, cy, 63.f, 1.9f, 1.25f, 10, false);
    DrawAircraftMark(cx, cy, 1.f);
    if (g_show_min[SM_ALT])
    {
        const int vs = VerticalSpeedFpm();
        const string alt = Thousands(int(g_alt_ft));
        const string vs_text = formatInt((vs < 0) ? -vs : vs);
        const float wa = c.Size(alt, 13.5f).x / c.k, wv = c.Size(vs_text, 11.5f).x / c.k;
        const float w = wa + 15.f + 14.f + wv;
        const float x = cx - w * 0.5f, y = cy - 33.f;
        c.dl.AddRectFilled(c.P(x - 6.f, y - 10.f), c.P(x + w + 6.f, y + 10.f), COL_BOX, 3.f * c.k);
        c.TextL(x, y, alt, 13.5f, COL_WHITE);
        c.TextL(x + wa + 3.f, y + 1.f, "ft", 9.5f, COL_TICK);
        const float ax = x + wa + 21.f;
        if (vs > 0)
            c.dl.AddTriangleFilled(c.P(ax, y - 4.f), c.P(ax + 4.f, y + 3.f), c.P(ax - 4.f, y + 3.f), COL_LAMP_ON);
        else if (vs < 0)
            c.dl.AddTriangleFilled(c.P(ax - 4.f, y - 3.f), c.P(ax + 4.f, y - 3.f), c.P(ax, y + 4.f), g_col_acc);
        c.TextL(ax + 8.f, y, vs_text, 11.5f, COL_WHITE);
    }
    const float half = (c.Size(speed, 25.f).x + c.Size("kt", 11.f).x) / c.k * 0.5f + 8.f;
    c.dl.AddRectFilled(c.P(cx - half, cy + 17.f), c.P(cx + half, cy + 46.f), COL_BOX, 4.f * c.k);
    TextRow(cx, cy + 31.5f, speed, 25.f, "kt", 11.f, 4.f);
    if (g_show_min[SM_HDG])
    {
        c.Text(cx, cy + 77.f, "HDG", 9.5f, COL_MUTED);
        c.Text(cx, cy + 94.f, HeadingText(), 20.f, g_col_acc);
        if (g_show_min[SM_TARGETS] && g_ap !is null && g_ap.getHeadingMode() == HEADING_FIXED)
            c.Text(cx, cy + 110.f, Pad3(g_hdg_value), 10.f, COL_TARGET);
    }
}

/// One revolution = 1000 ft
void DrawMinAltitude(float cx, float cy)
{
    const float R = MIN_ALT_R;
    MinFace(cx, cy, R);
    c.dl.AddCircle(c.P(cx, cy), R * 0.94f * c.k, COL_TRACK, 96, 4.8f * c.k);
    for (int i = 0; i < 50; i++)
    {
        MinTick(cx, cy, R, i * 7.2f, i % 5 == 0);
        if (i % 5 == 0)
            c.TextAt(c.Pol(cx, cy, R * 0.70f, i * 7.2f), formatInt(i / 5), 15.5f, COL_TICK);
    }
    const bool hold = g_show_min[SM_TARGETS] && g_ap !is null && g_ap.getAltitudeMode() == ALT_FIXED;
    if (hold)
        MinTarget(cx, cy, R * 0.97f, g_ap.getAltitudeValue() * 0.36f, 9.f);
    MinNeedle(cx, cy, R, (g_alt_ft - 1000.f * floor(g_alt_ft / 1000.f)) * 0.36f);
    c.Text(cx, cy - 27.f, "ALTITUDE x100", 9.f, COL_MUTED);
    c.Text(cx, cy - 4.f, Thousands(int(g_alt_ft)), 28.f, COL_WHITE);
    c.Text(cx, cy + 17.f, "ft", 12.f, COL_MUTED);
    if (hold)
        c.Text(cx, cy + 37.f, "AP " + Thousands(g_ap.getAltitudeValue()), 11.f, COL_TARGET);
}

/// 0 at 9 o'clock, 6000 ft/min in each direction; the needle never gets to the right side, where the number is
void DrawMinVerticalSpeed(float cx, float cy)
{
    const float R = MIN_SMALL_R;
    const int vs = VerticalSpeedFpm();
    const float a = -90.f + clampf(float(vs), -6000.f, 6000.f) * 0.0225f;
    MinFace(cx, cy, R);
    c.Arc(cx, cy, R * 0.91f, -225.f, 45.f, COL_TRACK, 2.6f);
    c.Arc(cx, cy, R * 0.91f, -90.f, a, (vs >= 0) ? COL_LAMP_ON : g_col_acc, 3.f);
    for (int i = -6; i <= 6; i++)
    {
        const bool major = (i % 2 == 0);
        c.Ray(cx, cy, -90.f + i * 22.5f, R * (major ? 0.74f : 0.8f), R * 0.86f, major ? COL_TICK : COL_DIM, major ? 1.5f : 1.f);
    }
    c.Ray(cx, cy, a, -5.f, R * 0.7f, g_col_needle, 2.2f);
    c.dl.AddCircleFilled(c.P(cx, cy), 2.8f * c.k, g_col_needle, 16);
    c.Text(cx + 17.f, cy - 2.f, (vs == 0) ? "0" : formatInt(vs, "+"), 10.5f, COL_WHITE);
    c.Text(cx + 17.f, cy + 9.f, "fpm", 8.5f, COL_MUTED);
}

void DrawMinAttitude(float cx, float cy)
{
    const float R = MIN_SMALL_R;
    MinFace(cx, cy, R);
    DrawHorizon(cx, cy, R - 4.f, 1.1f, 0.8f, 0, false);
    DrawAircraftMark(cx, cy, 0.62f);
    c.dl.AddRectFilled(c.P(cx - 27.f, cy + 14.5f), c.P(cx + 27.f, cy + 28.f), COL_BOX, 3.f * c.k);
    c.Text(cx, cy + 21.f, formatInt(round_i(g_pitch_deg), "+") + " / " + formatInt(round_i(g_roll_deg), "+"), 10.f, COL_WHITE);
}

void DrawMinCompass(float cx, float cy)
{
    const float R = MIN_SMALL_R;
    const float hdg = Heading();
    const array<string> names = { "N", "E", "S", "W" };
    MinFace(cx, cy, R);
    for (int i = 0; i < 36; i++)
    {
        const bool major = (i % 3 == 0);
        const float a = i * 10.f - hdg;
        c.Ray(cx, cy, a, R * (major ? 0.8f : 0.86f), R * 0.93f, major ? COL_TICK : COL_DIM, major ? 1.4f : 1.f);
        if (i % 9 == 0)
            c.TextAt(c.Pol(cx, cy, R * 0.64f, a), names[i / 9], 11.f, (i == 0) ? g_col_acc : COL_TICK);
    }
    if (g_show_min[SM_TARGETS] && g_ap !is null && g_ap.getHeadingMode() == HEADING_FIXED)
        MinTarget(cx, cy, R * 0.97f, float(g_hdg_value) - hdg, 7.f);
    c.dl.AddTriangleFilled(c.P(cx, cy - R + 8.f), c.P(cx - 3.5f, cy - R + 1.f), c.P(cx + 3.5f, cy - R + 1.f), g_col_acc);
    c.Text(cx, cy, HeadingText(), 13.f, COL_WHITE);
}

/// Throttle per engine; the number below starts and stops the engine: green = running, red = failed
void DrawMinLevers(const Elem@ e)
{
    MinCard(e.x, e.y, e.w, e.h, 9.f);
    const float col_w = (e.w - 4.f) / g_n;
    const float ty = e.y + 9.f, th = e.h - 32.f;
    for (int i = 0; i < g_n; i++)
    {
        AircraftEngineClass@ ae = thisActor.getAircraftEngine(i);
        if (ae is null)
            continue;
        const float cx = e.x + 2.f + col_w * (i + 0.5f);
        const float hy = ty + (1.f - clampf(ae.getThrottle(), 0.f, 1.f)) * (th - 8.f) + 4.f; // middle of the handle
        c.dl.AddRectFilled(c.P(cx - 3.f, ty), c.P(cx + 3.f, ty + th), COL_TRACK, 3.f * c.k);
        c.dl.AddRectFilled(c.P(cx - 3.f, hy), c.P(cx + 3.f, ty + th), g_col_acc, 3.f * c.k);
        c.dl.AddRectFilled(c.P(cx - 6.f, hy - 3.f), c.P(cx + 6.f, hy + 3.f), g_col_needle, 2.f * c.k);
        ThrottleArea(ae, i, cx - col_w * 0.5f, col_w, ty, th);

        const bool failed = ae.isFailed();
        const bool running = ae.getIgnition();
        const float by = ty + th + 5.f;
        c.Text(cx, by + 7.f, formatInt(i + 1), 12.f, failed ? COL_RED : (running ? COL_LAMP_ON : COL_DIM));
        if (Hit(cx - col_w * 0.5f, by, col_w, 15.f))
            ae.flipStart();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Engine " + (i + 1) + ": " + (failed ? "failed" : (running ? "on - click to stop" : "off - click to start")));
    }
}

/// Returns true when clicked
bool MinLamp(float &inout x, float cy, float w, const string&in text, bool on, const color&in col)
{
    const color shown = on ? col : COL_DIM;
    c.dl.AddRect(c.P(x, cy - 9.f), c.P(x + w, cy + 9.f), shown, 3.f * c.k, 15, 1.f * c.k);
    c.Text(x + w * 0.5f, cy, text, 10.6f, shown);
    const bool clicked = Hit(x, cy - 9.f, w, 18.f);
    x += w + 6.f;
    return clicked;
}

void DrawMinLamps(const Elem@ e)
{
    AutopilotClass@ ap = g_ap;
    MinCard(e.x, e.y, e.w, e.h, 9.f);
    const float cy = e.y + e.h * 0.5f;
    const bool brake = thisActor.getParkingBrake();
    const color brake_col = brake ? COL_RED : COL_DIM;
    c.dl.AddCircle(c.P(e.x + 20.f, cy), 9.f * c.k, brake_col, 32, 1.7f * c.k);
    c.Text(e.x + 20.f, cy, "P", 11.5f, brake_col);
    if (Hit(e.x + 11.f, cy - 9.f, 18.f, 18.f))
        thisActor.parkingbrakeToggle();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Parking brake");

    float x = e.x + 36.f;
    const int flaps = thisActor.getAircraftFlaps();
    MinLamp(x, cy, 55.f, "FLAPS " + flaps, flaps > 0, g_col_acc);
    MinLamp(x, cy, 52.f, "AIR BRK", thisActor.getAirbrakeIntensity() > 0.f, g_col_acc);
    MinLamp(x, cy, 28.f, "AP", ap !is null && (ap.getHeadingMode() != HEADING_NONE || ap.getAltitudeMode() != ALT_NONE), COL_LAMP_ON);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Autopilot: set it up in the full panel");
    if (MinLamp(x, cy, 38.f, "ATHR", ap !is null && ap.getIASMode(), COL_LAMP_ON) && ap !is null)
        ap.toggleIAS();
    if (MinLamp(x, cy, 42.f, "GPWS", ap !is null && ap.getGPWSMode(), COL_LAMP_ON) && ap !is null)
        ap.toggleGPWS();
}

void main()
{
    LoadSettings();
}

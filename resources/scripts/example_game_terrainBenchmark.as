// Reproducible render benchmark for the loaded terrain.
// ===================================================
// 1. Record the views to measure: move the camera (on foot, or free camera with
//    SHIFT+C) to a spot and press "Add current view". The views are saved per
//    terrain (cache folder, file terrainBenchmark_<terrain>.asdata), so every
//    later run uses exactly the same camera positions and directions.
// 2. Press "Run": the camera visits every view and measures it after a warmup -
//    FPS (average, minimum, 99th percentile frame time), batches (draw calls)
//    and triangles, and which kind of scene object the draw calls come from
//    (Entity, StaticGeometry, terrain, ...; main render and shadow renders).
// Same views + same settings + same window size = comparable runs
// (e.g. gfx_static_objects off/on). Turn off VSync, it caps the FPS.
//
// Usage: load a terrain, open the console and type:
//     loadscript example_game_terrainBenchmark.as
// Results go to RoR.log (lines starting with "TerrainBenchmark") and can be
// copied as CSV from the window.

// Window [X] button handler
#include "imgui_utils.as"
imgui_utils::CloseWindowPrompt closeBtnHandler;

const float WARMUP_SECONDS = 2.5f;     // let paged geometry, LODs and shadows settle after the camera jump
const float MEASURE_SECONDS = 4.f;

class BenchView
{
    vector3 pos;
    quaternion rot;

    // results
    int frames = 0;
    float seconds = 0.f;
    float avgFps = 0.f;
    float minFps = 0.f;
    float p99FrameMs = 0.f;
    float avgBatches = 0.f;
    float avgTriangles = 0.f;
    string breakdown;        // draw calls per frame by kind of scene object, e.g. "main:Entity=1200 shadow:Entity=300"
}

// Draw calls by kind of scene object, summed over the views (per frame averages)
array<string> g_breakdown_names;
array<double> g_breakdown_sums;

array<BenchView@> g_views;
LocalStorageClass@ g_storage;
int g_current = -1;          // index of the measured view, -1 = not running
float g_view_time = 0.f;     // seconds since the camera jumped to the current view
array<float> g_frame_times;
double g_batch_sum = 0.0;
double g_tri_sum = 0.0;
bool g_is_finished = false;
string g_fps_limit_backup;
string g_csv;
string g_summary;
string g_summary_breakdown;

void main()
{
    TerrainClass@ terrain = game.getTerrain();
    if (terrain is null)
    {
        game.log("TerrainBenchmark: no terrain loaded");
        return;
    }
    @g_storage = LocalStorageClass("terrainBenchmark_" + terrain.getTerrainName(), "views");
    LoadViews();
}

// ---- Recorded views ----

void LoadViews()
{
    g_views.resize(0);
    int count = g_storage.getInt("count");
    for (int i = 0; i < count; i++)
    {
        BenchView@ view = BenchView();
        view.pos = g_storage.getVector3("pos" + i);
        view.rot = g_storage.getQuaternion("rot" + i);
        g_views.insertLast(view);
    }
}

void SaveViews()
{
    g_storage.setInt("count", int(g_views.length()));
    for (uint i = 0; i < g_views.length(); i++)
    {
        g_storage.setVector3("pos" + i, g_views[i].pos);
        g_storage.setQuaternion("rot" + i, g_views[i].rot);
    }
    g_storage.save();
}

void AddCurrentView()
{
    BenchView@ view = BenchView();
    view.pos = game.getCameraPosition();
    view.rot = game.getCameraOrientation();
    g_views.insertLast(view);
    SaveViews();
}

// ---- Measurement ----

string CVarStr(string name)
{
    CVarClass@ cvar = console.cVarFind(name);
    if (cvar is null)
    {
        return "?";
    }
    return cvar.getStr();
}

void StartBenchmark()
{
    if (g_views.length() == 0)
    {
        return;
    }
    // The FPS limit would cap the measurement.
    g_fps_limit_backup = CVarStr("gfx_fps_limit");
    console.cVarSet("gfx_fps_limit", "0");

    TerrainClass@ terrain = game.getTerrain();
    vector2 display = game.getDisplaySize();
    string header = "TerrainBenchmark: terrain=" + terrain.getTerrainName()
        + " display=" + int(display.x) + "x" + int(display.y)
        + " gfx_static_objects=" + CVarStr("gfx_static_objects")
        + " gfx_sight_range=" + CVarStr("gfx_sight_range")
        + " gfx_vegetation_mode=" + CVarStr("gfx_vegetation_mode")
        + " gfx_shadow_type=" + CVarStr("gfx_shadow_type")
        + " gfx_water_mode=" + CVarStr("gfx_water_mode")
        + " gfx_sky_mode=" + CVarStr("gfx_sky_mode")
        + " views=" + g_views.length();
    game.log(header);
    g_csv = "view;x;y;z;frames;avg_fps;min_fps;p99_frame_ms;batches;triangles;draw_calls_by_object\n";
    g_summary = "";
    g_summary_breakdown = "";
    g_breakdown_names.resize(0);
    g_breakdown_sums.resize(0);
    g_is_finished = false;
    game.setDrawCallBreakdownEnabled(true);
    BeginView(0);
}

void BeginView(int index)
{
    g_current = index;
    g_view_time = 0.f;
    g_frame_times.resize(0);
    g_batch_sum = 0.0;
    g_tri_sum = 0.0;
}

void FinishView(BenchView@ view)
{
    view.frames = int(g_frame_times.length());
    view.seconds = 0.f;
    float max_dt = 0.f;
    for (uint i = 0; i < g_frame_times.length(); i++)
    {
        view.seconds += g_frame_times[i];
        if (g_frame_times[i] > max_dt)
        {
            max_dt = g_frame_times[i];
        }
    }
    if (view.frames > 0 && view.seconds > 0.f)
    {
        view.avgFps = view.frames / view.seconds;
        view.minFps = (max_dt > 0.f) ? 1.f / max_dt : 0.f;
        g_frame_times.sortAsc();
        view.p99FrameMs = g_frame_times[uint(0.99f * (g_frame_times.length() - 1))] * 1000.f;
        view.avgBatches = float(g_batch_sum / view.frames);
        view.avgTriangles = float(g_tri_sum / view.frames);
        view.breakdown = ReadBreakdown(view.frames, view.avgBatches);
    }

    string line = g_current
        + ";" + formatFloat(view.pos.x, "", 0, 1) + ";" + formatFloat(view.pos.y, "", 0, 1) + ";" + formatFloat(view.pos.z, "", 0, 1)
        + ";" + view.frames
        + ";" + formatFloat(view.avgFps, "", 0, 1) + ";" + formatFloat(view.minFps, "", 0, 1)
        + ";" + formatFloat(view.p99FrameMs, "", 0, 2)
        + ";" + int(view.avgBatches) + ";" + int(view.avgTriangles)
        + ";" + view.breakdown;
    g_csv += line + "\n";
    game.log("TerrainBenchmark: " + line);
}

void AddToBreakdownSum(string name, double value)
{
    for (uint i = 0; i < g_breakdown_names.length(); i++)
    {
        if (g_breakdown_names[i] == name)
        {
            g_breakdown_sums[i] += value;
            return;
        }
    }
    g_breakdown_names.insertLast(name);
    g_breakdown_sums.insertLast(value);
}

// Reads the draw calls counted since the view's measurement started, as per frame averages.
// Draw calls the scene manager does not see (e.g. MyGUI) are the rest of the batch count: "unlisted".
string ReadBreakdown(int frames, float avgBatches)
{
    array<string>@ entries = game.getDrawCallBreakdown().split(";");
    string result;
    double listed = 0.0;
    for (uint i = 0; i < entries.length(); i++)
    {
        array<string>@ pair = entries[i].split("=");
        if (pair.length() != 2)
        {
            continue;
        }
        double per_frame = double(parseInt(pair[1])) / frames;
        if (pair[0].findFirst(" triangles") < 0 && pair[0].findFirst(" us") < 0) // These are not draw calls
        {
            listed += per_frame;
        }
        AddToBreakdownSum(pair[0], per_frame);
        result += (result.isEmpty() ? "" : " ") + pair[0] + "=" + int(per_frame);
    }
    double unlisted = avgBatches - listed;
    if (unlisted >= 1.0)
    {
        AddToBreakdownSum("unlisted", unlisted);
        result += " unlisted=" + int(unlisted);
    }
    return result;
}

// Average over all views, largest first
string FormatBreakdownSummary()
{
    array<uint> order;
    for (uint i = 0; i < g_breakdown_names.length(); i++)
    {
        order.insertLast(i);
    }
    for (uint i = 0; i < order.length(); i++) // few entries - selection sort is fine
    {
        for (uint j = i + 1; j < order.length(); j++)
        {
            if (g_breakdown_sums[order[j]] > g_breakdown_sums[order[i]])
            {
                uint tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }
    string result;
    for (uint i = 0; i < order.length(); i++)
    {
        result += (result.isEmpty() ? "" : " ") + g_breakdown_names[order[i]] + "=" + int(g_breakdown_sums[order[i]] / g_views.length());
    }
    return result;
}

void FinishBenchmark()
{
    int frames = 0;
    float seconds = 0.f;
    double batches = 0.0;
    double triangles = 0.0;
    float worst_min_fps = 1000000.f;
    for (uint i = 0; i < g_views.length(); i++)
    {
        frames += g_views[i].frames;
        seconds += g_views[i].seconds;
        batches += g_views[i].avgBatches;
        triangles += g_views[i].avgTriangles;
        if (g_views[i].minFps < worst_min_fps)
        {
            worst_min_fps = g_views[i].minFps;
        }
    }
    float avg_fps = (seconds > 0.f) ? frames / seconds : 0.f;
    g_summary = "avg_fps=" + formatFloat(avg_fps, "", 0, 1)
        + " worst_min_fps=" + formatFloat(worst_min_fps, "", 0, 1)
        + " avg_batches=" + int(batches / g_views.length())
        + " avg_triangles=" + int(triangles / g_views.length());
    game.log("TerrainBenchmark: SUMMARY " + g_summary);
    g_summary_breakdown = FormatBreakdownSummary();
    game.log("TerrainBenchmark: DRAW CALLS BY OBJECT " + g_summary_breakdown);
    g_csv += "# " + g_summary + "\n# draw calls by object: " + g_summary_breakdown + "\n";

    game.setDrawCallBreakdownEnabled(false);
    console.cVarSet("gfx_fps_limit", g_fps_limit_backup);
    g_current = -1;
    g_is_finished = true;
}

void AbortBenchmark()
{
    if (g_current >= 0)
    {
        console.cVarSet("gfx_fps_limit", g_fps_limit_backup);
        game.setDrawCallBreakdownEnabled(false);
        game.log("TerrainBenchmark: aborted");
    }
    g_current = -1;
}

// `frameStep()` runs every frame; `dt` is the real frame time in seconds.
void frameStep(float dt)
{
    if (g_storage is null)
    {
        return; // no terrain
    }
    if (g_current >= 0)
    {
        BenchView@ view = g_views[g_current];
        game.setCameraPosition(view.pos); // every frame, the regular camera would move it back
        game.setCameraOrientation(view.rot);

        g_view_time += dt;
        if (g_view_time > WARMUP_SECONDS)
        {
            if (g_frame_times.length() == 0)
            {
                game.resetDrawCallBreakdown(); // map the objects present after the warmup (paged vegetation etc.)
            }
            // Statistics are of the last rendered frame, which used this view too.
            g_frame_times.insertLast(dt);
            g_batch_sum += game.getBatchCount();
            g_tri_sum += game.getTriangleCount();
        }
        if (g_view_time > WARMUP_SECONDS + MEASURE_SECONDS)
        {
            FinishView(view);
            if (g_current + 1 < int(g_views.length()))
            {
                BeginView(g_current + 1);
            }
            else
            {
                FinishBenchmark();
            }
        }
    }

    DrawWindow();
}

void DrawWindow()
{
    if (ImGui::Begin("Terrain benchmark", closeBtnHandler.windowOpen, ImGuiWindowFlags_AlwaysAutoResize))
    {
        closeBtnHandler.draw();
        if (closeBtnHandler.exitRequested)
        {
            AbortBenchmark(); // restores the FPS limit before the script is unloaded
        }

        if (g_current >= 0)
        {
            float total = (WARMUP_SECONDS + MEASURE_SECONDS) * g_views.length();
            float done = (WARMUP_SECONDS + MEASURE_SECONDS) * g_current + g_view_time;
            ImGui::Text("View " + (g_current + 1) + " / " + g_views.length());
            ImGui::ProgressBar(done / total, vector2(300, 0));
            if (ImGui::Button("Abort"))
            {
                AbortBenchmark();
            }
        }
        else
        {
            ImGui::Text("Recorded views: " + g_views.length());
            if (ImGui::Button("Add current view"))
            {
                AddCurrentView();
            }
            ImGui::SameLine();
            if (ImGui::Button("Remove last") && g_views.length() > 0)
            {
                g_views.removeLast();
                SaveViews();
            }
            ImGui::TextDisabled("On foot or free camera (SHIFT+C); aim at what should be measured.");

            if (g_views.length() > 0)
            {
                ImGui::Separator();
                if (ImGui::Button("Run (" + int((WARMUP_SECONDS + MEASURE_SECONDS) * g_views.length()) + " s)"))
                {
                    StartBenchmark();
                }
            }
            if (g_is_finished)
            {
                ImGui::Separator();
                ImGui::Text(g_summary);
                ImGui::TextWrapped("Draw calls per frame by object: " + g_summary_breakdown);
                if (ImGui::Button("Copy CSV"))
                {
                    ImGui::SetClipboardText(g_csv);
                }
            }
        }
        ImGui::End();
    }
}

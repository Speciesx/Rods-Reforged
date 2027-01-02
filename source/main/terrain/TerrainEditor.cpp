/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2020 Petr Ohlidal

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

#include "TerrainEditor.h"

#include "AppContext.h"
#include "Actor.h"
#include "CacheSystem.h"
#include "CameraManager.h"
#include "Console.h"
#include "ContentManager.h"
#include "GameContext.h"
#include "GfxScene.h"
#include "GUIManager.h"
#include "InputEngine.h"
#include "OgreImGui.h"
#include "RailTrack.h"
#include "Terrain.h"
#include "ProceduralManager.h"
#include "TerrainEditorTool.h"
#include "TerrainExporter.h"
#include "TerrainGeometryManager.h"
#include "TerrainGroundConverter.h"
#include "TerrainHeightWriter.h"
#include "TerrainLandscaper.h"
#include "TerrainObjectManager.h"
#include "TerrainObjectPlacer.h"
#include "TerrainPainter.h"
#include "TerrainPicker.h"
#include "TerrainRiverBuilder.h"
#include "TerrainRoadBuilder.h"
#include "TerrainSculptor.h"
#include "TerrainSelection.h"
#include "TerrainTreePainter.h"
#include "TerrainGrassPainter.h"
#include "Terrn2FileFormat.h"
#include "TObjFileFormat.h"
#include "PlatformUtils.h"
#include "Utils.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

using namespace RoR;
using namespace Ogre;

const TerrainEditorObjectPtr TerrainEditor::TERRAINEDITOROBJECTPTR_NULL; // Dummy value to be returned as const reference.

TerrainEditor::TerrainEditor():
    m_brush(std::make_unique<TerrainBrush>()),
    m_history(std::make_unique<TerrainEditHistory>()),
    m_group(std::make_unique<TerrainSelection>())
{
    m_sculptor = std::make_unique<TerrainSculptor>(*m_history, *m_brush);
    m_painter = std::make_unique<TerrainPainter>(*m_history, *m_brush);
    m_tree_painter = std::make_unique<TerrainTreePainter>(*m_history, *m_brush);
    m_grass_painter = std::make_unique<TerrainGrassPainter>(*m_history, *m_brush);
    m_placer = std::make_unique<TerrainObjectPlacer>(*m_history, *m_brush, *m_tree_painter);
    m_road_builder = std::make_unique<TerrainRoadBuilder>(*m_history, *m_brush, *m_sculptor, *m_tree_painter);
    m_river_builder = std::make_unique<TerrainRiverBuilder>(*m_history, *m_brush, *m_sculptor, *m_painter, *m_tree_painter);
    m_landscaper = std::make_unique<TerrainLandscaper>(*m_history, *m_brush, *m_sculptor, *m_painter, *m_river_builder);
    m_ground_converter = std::make_unique<TerrainGroundConverter>(*m_history, *m_brush, *m_painter);
    m_landscaper->undo = [this]
    {
        this->RequestUndo();
        this->HandleRequests();
    };
    m_sculptor->on_brush_finished = [this](TerrainSculptor::GroundChange const& get_change) { m_road_builder->FollowGround(get_change); };
    m_road_builder->place_object = [this](std::string const& odef_name, Ogre::Vector3 const& position, Ogre::Vector3 const& rotation)
    {
        m_placer->PlaceObject(odef_name, position, rotation);
    };
    m_road_builder->move_trains = [this](std::vector<RailTrack> const& old_tracks, std::function<Vector3(Vector3 const&)> const& follow)
    {
        this->MoveTrains(old_tracks, follow);
    };
    m_road_builder->delete_object = [this](TerrainEditorObjectPtr const& object)
    {
        TerrainEditorObjectPtrVec const& objects = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();
        const auto found = std::find(objects.begin(), objects.end(), object);
        if (found != objects.end()) { m_placer->Delete(static_cast<TerrainEditorObjectID_t>(found - objects.begin())); }
    };
    m_river_builder->on_ground_changed = [this] { m_road_builder->UpdateAllBridges(); };
}

TerrainEditor::~TerrainEditor() = default;

/// Key codes are physical positions. Follow the label instead: on a QWERTZ keyboard 'Y' and 'Z' trade places.
static KeyCode GetKeyLabelled(KeyCode key)
{
    const bool swapped_yz = App::GetInputEngine()->getKeyLabel(KC_Y) == "Z";
    if (swapped_yz && key == KC_Y)
        return KC_Z;
    if (swapped_yz && key == KC_Z)
        return KC_Y;
    return key;
}

static bool IsEitherKeyDown(KeyCode left, KeyCode right)
{
    return App::GetInputEngine()->isKeyDown(left) || App::GetInputEngine()->isKeyDown(right);
}

bool TerrainEditor::IsTogglePressed()
{
    // By position, the default Ctrl+Y would be the undo key Ctrl+Z of a QWERTZ keyboard
    if (App::GetInputEngine()->getEventCommand(EV_COMMON_TOGGLE_TERRAIN_EDITOR) == "EXPL+CTRL+Y")
    {
        return IsEitherKeyDown(KC_LCONTROL, KC_RCONTROL)
            && !IsEitherKeyDown(KC_LSHIFT, KC_RSHIFT) && !IsEitherKeyDown(KC_LMENU, KC_RMENU)
            && App::GetInputEngine()->isKeyDownValueBounce(GetKeyLabelled(KC_Y));
    }
    return App::GetInputEngine()->getEventBoolValueBounce(EV_COMMON_TOGGLE_TERRAIN_EDITOR);
}

struct TerrainEditor::TransformCommand: public TerrainEditCommand
{
    void Undo() override { this->Apply(old_position, old_rotation); }
    void Redo() override { this->Apply(new_position, new_rotation); }

    void Apply(Vector3 const& position, Vector3 const& rotation)
    {
        // By name: deleting an object and undoing that makes a new one
        for (TerrainEditorObjectPtr& object : App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects())
        {
            if (object->instance_name == instance_name)
            {
                object->setPosition(position);
                object->setRotation(rotation);
                return;
            }
        }
    }

    std::string instance_name;
    Vector3     old_position, old_rotation;
    Vector3     new_position, new_rotation;
};

struct TerrainEditor::WaterCommand: public TerrainEditCommand
{
    WaterCommand(TerrainEditor& editor, Water const& before, Water const& after):
        owner(editor), old_water(before), new_water(after) {}

    void Undo() override { owner.SetWater(old_water); }
    void Redo() override { owner.SetWater(new_water); }

    TerrainEditor& owner;
    Water          old_water;
    Water          new_water;
};

TerrainEditor::Water TerrainEditor::GetWater()
{
    Terrn2DocumentPtr def = App::GetGameContext()->GetTerrain()->GetDef();
    return { def->has_water, def->water_height };
}

void TerrainEditor::SetWater(Water const& water)
{
    App::GetGameContext()->GetTerrain()->SetWater(water.exists, water.height);
    m_is_water_unsaved = true;
}

void TerrainEditor::CommitTransform()
{
    if (this->IsTreeSelected())
    {
        m_tree_painter->FinishMove(m_selected_tree_id, *m_tracked_tree);
        this->TrackTransform();
        return;
    }
    if (this->IsGroupSelected())
    {
        m_history->BeginGroup();
        this->PlaceTrees(/*is_final:*/true); // First: objects clear the trees below them
        const std::vector<TerrainSelection::Object> objects = m_group->objects;
        for (TerrainSelection::Object const& member : objects) { this->CommitObject(member.object, member.tracked_position, member.tracked_rotation); }
        m_history->EndGroup();
        this->PruneGroup();
        this->TrackTransform();
        return;
    }
    if (m_selected_object_id == TERRAINEDITOROBJECTID_INVALID)
        return;

    this->CommitObject(this->FetchSelectedObject(), m_tracked_position, m_tracked_rotation);
    this->TrackTransform();
}

void TerrainEditor::PushTransform(TerrainEditorObjectPtr const& object, Vector3 const& old_position, Vector3 const& old_rotation)
{
    App::GetGameContext()->GetTerrain()->getObjectManager()->EnsureUniqueInstanceName(object);
    auto command = std::make_unique<TransformCommand>();
    command->instance_name = object->instance_name;
    command->old_position = old_position;
    command->old_rotation = old_rotation;
    command->new_position = object->position;
    command->new_rotation = object->rotation;
    m_history->Push(std::move(command));
}

void TerrainEditor::MoveTrains(std::vector<RailTrack> const& old_tracks, std::function<Vector3(Vector3 const&)> const& follow)
{
    static const float RANGE = 20.f; // From where it would be to the track

    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    const std::vector<RailTrack> tracks = objects->CollectRailTracks();
    for (TerrainEditorObjectPtr const& object : objects->GetEditorObjects())
    {
        const bool is_train = (object->special_object_type == TObjSpecialObject::TRUCK || object->special_object_type == TObjSpecialObject::LOAD) && !IsSwitch(object->name);
        const bool is_moved_itself = std::any_of(m_group->objects.begin(), m_group->objects.end(),
            [&object](TerrainSelection::Object const& member) { return member.object == object; });
        if (!is_train || is_moved_itself)
            continue;

        const Vector3 x_axis = TerrainObjectManager::CalcVehicleOrientation(object) * Vector3::UNIT_X;
        TrackPlace place;
        if (!FindTrackUnder(old_tracks, object->position, x_axis, place) || FindTrackUnder(tracks, object->position, x_axis, place))
            continue;

        const Vector3 target = follow(object->position);
        Vector3 new_axis = follow(object->position + x_axis) - target;
        if (new_axis.isZeroLength()) { new_axis = x_axis; } // At the end of the track
        if (!FindStraightTrack(tracks, [&target](float) { return target; }, RANGE, place))
            continue; // No track any more, `UpdateActorPlaces()` puts it onto the ground

        const Vector3 old_position = object->position, old_rotation = object->rotation;
        object->setPosition(place.position);
        object->setRotation(GetTrackRotation(place.direction.dotProduct(new_axis) < 0.f ? -place.direction : place.direction));
        this->PushTransform(object, old_position, old_rotation);
    }
}

void TerrainEditor::CommitObject(TerrainEditorObjectPtr const& object, Vector3 const& start_position, Vector3 const& start_rotation)
{
    static const float SAME_PLACE = 0.05f;

    if (object->position == start_position && object->rotation == start_rotation)
        return;

    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    m_history->BeginGroup();
    this->PushTransform(object, start_position, start_rotation);
    const std::string switch_name = GetSwitchName(object->name); // A turnout takes its switch along
    for (TerrainEditorObjectPtr const& other : objects->GetEditorObjects())
    {
        if (!switch_name.empty() && other->name == switch_name && other->position.positionEquals(start_position, SAME_PLACE))
        {
            const Vector3 old_position = other->position, old_rotation = other->rotation;
            other->setPosition(object->position);
            other->setRotation(object->rotation);
            this->PushTransform(other, old_position, old_rotation);
            break;
        }
    }
    if (object->special_object_type == TObjSpecialObject::NONE && GetRailPieces().count(object->name) != 0)
    {
        const Ogre::Quaternion old_orientation = TerrainObjectManager::CalcObjectOrientation(start_rotation, /*mode_standard:*/true);
        const Ogre::Quaternion turn = TerrainObjectManager::CalcObjectOrientation(object->rotation, /*mode_standard:*/true) * old_orientation.Inverse();
        this->MoveTrains(MakeRailTracks(object->name, start_position, old_orientation),
            [&](Vector3 const& place) { return object->position + turn * (place - start_position); });
    }
    m_placer->ClearTreesUnder(object);
    m_history->EndGroup();
}

void TerrainEditor::TrackTransform()
{
    if (this->IsTreeSelected())
    {
        m_tracked_tree = std::make_unique<TObjTreeInstance>(App::GetGameContext()->GetTerrain()->getObjectManager()->GetPaintedTrees().at(m_selected_tree_id).def);
        return;
    }
    if (this->IsGroupSelected())
    {
        TerrainPtr terrain = App::GetGameContext()->GetTerrain();
        Ogre::AxisAlignedBox area;
        for (TerrainSelection::Object& member : m_group->objects)
        {
            member.tracked_position = member.object->position;
            member.tracked_rotation = member.object->rotation;
            area.merge(member.tracked_position);
        }
        for (TerrainSelection::Tree& member : m_group->trees)
        {
            member.tracked = member.placed = terrain->getObjectManager()->GetPaintedTrees().at(member.id).def;
            area.merge(Ogre::Vector3(member.tracked.x, terrain->getHeightAt(member.tracked.x, member.tracked.z), member.tracked.z));
        }
        m_group_middle = m_tracked_group_middle = area.isFinite() ? area.getCenter() : Ogre::Vector3::ZERO;
        return;
    }
    if (m_selected_object_id == TERRAINEDITOROBJECTID_INVALID)
        return;

    m_tracked_position = this->FetchSelectedObject()->position;
    m_tracked_rotation = this->FetchSelectedObject()->rotation;
    const TObjSpecialObject type = this->FetchSelectedObject()->special_object_type;
    m_is_on_rails = (type == TObjSpecialObject::TRUCK || type == TObjSpecialObject::LOAD)
        && (Ogre::StringUtil::endsWith(this->FetchSelectedObject()->name, ".train")
            || App::GetGameContext()->GetTerrain()->getObjectManager()->GetActorPlace(this->FetchSelectedObject()).ground == SpawnGround::TRACK);
}

void TerrainEditor::OnObjectRemoved(TerrainEditorObjectID_t id)
{
    if (id == m_selected_object_id)
        m_selected_object_id = TERRAINEDITOROBJECTID_INVALID;
    else if (id < m_selected_object_id)
        m_selected_object_id--;

    this->PruneGroup();
}

void TerrainEditor::PruneGroup()
{
    if (!this->IsGroupSelected())
        return;

    TerrainObjectManager* manager = App::GetGameContext()->GetTerrain()->getObjectManager();
    TerrainEditorObjectPtrVec const& list = manager->GetEditorObjects();
    std::vector<TerrainSelection::Object>& objects = m_group->objects;
    const size_t old_count = objects.size();
    objects.erase(std::remove_if(objects.begin(), objects.end(), [&list](TerrainSelection::Object const& member)
        { return std::find(list.begin(), list.end(), member.object) == list.end(); }), objects.end());
    std::vector<TerrainSelection::Tree>& trees = m_group->trees;
    trees.erase(std::remove_if(trees.begin(), trees.end(), [manager](TerrainSelection::Tree const& member)
        { return manager->GetPaintedTrees().count(member.id) == 0; }), trees.end());
    std::vector<TerrainSelection::RoadPiece>& pieces = m_group->road_pieces;
    pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [](TerrainSelection::RoadPiece const& member)
        { return member.handle.point >= member.handle.road->getNumPoints(); }), pieces.end());
    std::vector<TerrainRiverBuilder::RiverPtr>& waters = m_group->waters;
    waters.erase(std::remove_if(waters.begin(), waters.end(), [](TerrainRiverBuilder::RiverPtr const& river)
        { return !TerrainRiverBuilder::IsOnMap(river); }), waters.end());
    if (objects.size() != old_count) { this->UpdateHighlight(); }
}

std::vector<std::string> TerrainEditor::GetRecentTerrains()
{
    return Ogre::StringUtil::split(App::app_recent_editor_terrains->getStr(), "|");
}

static void RememberRecentTerrain(CacheEntryPtr const& entry)
{
    const size_t max_count = 8;
    const std::string filename = App::GetCacheSystem()->GetQualifiedFilename(entry);
    std::string list = filename;
    size_t count = 1;
    for (std::string const& other : TerrainEditor::GetRecentTerrains())
    {
        if (other != filename && count < max_count)
        {
            list += "|" + other;
            count++;
        }
    }
    App::app_recent_editor_terrains->setStr(list);
}

void TerrainEditor::Enter()
{
    m_placer->LoadNewContent();
    m_grass_painter->RefreshTypes();
    m_placer->GetObjectNames(); // Takes a moment, better now than on the first use
    m_river_builder->Load(App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup());
    m_is_camera_switched = App::GetCameraManager()->StartFreeCamera();
    RememberRecentTerrain(this->GetSavedEntry());
}

void TerrainEditor::Leave()
{
    if (m_is_camera_switched)
    {
        App::GetCameraManager()->StopFreeCamera(); // Unless the user has switched it already
        m_is_camera_switched = false;
    }
    this->ClearSelectedObject();
    this->Deactivate();
    m_is_undo_requested = m_is_redo_requested = m_is_revert_requested = false;
    m_is_finish_road_requested = m_is_select_requested = false;
    m_was_mouse_down = false;

    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    objects->ReloadVegetation(m_sculptor->TakeChangedAreas());
    objects->RefreshMovedObjects();
    objects->UpdateActorPlaces(); // The collisions of moved objects are up to date now
    m_actor_places_state = m_history->GetStateId();

    if (m_history->GetStateId() != m_survey_map_state)
    {
        App::GetGuiManager()->SurveyMap.RefreshTerrainTextures();
        m_survey_map_state = m_history->GetStateId();
    }
}

TerrainEditorMode TerrainEditor::GetMode() const
{
    return m_mode;
}

void TerrainEditor::SetMode(TerrainEditorMode mode)
{
    if (mode == m_mode)
        return;

    this->Deactivate();
    m_mode = mode;
    m_is_select_requested = false;
    m_river_builder->SetLakeMode(mode == TerrainEditorMode::LAKE);
    m_placer->rails = (mode == TerrainEditorMode::RAILS);
    m_road_builder->SetRailMode(mode == TerrainEditorMode::RAILWAY);
    m_placer->vehicles = (mode == TerrainEditorMode::VEHICLES);
}

void TerrainEditor::Deactivate()
{
    if (TerrainTool* tool = this->GetActiveTool())
    {
        tool->Deactivate();
    }
    m_is_stroke_held = false;
    m_is_cursor_valid = false;
}

bool TerrainEditor::IsSelecting() const
{
    return m_mode == TerrainEditorMode::SELECT || (m_mode == TerrainEditorMode::OBJECTS && m_placer->object_name.empty());
}

TerrainTool* TerrainEditor::GetActiveTool() const
{
    switch (this->GetMode())
    {
    case TerrainEditorMode::SHAPE:   return m_sculptor.get();
    case TerrainEditorMode::LANDSCAPE: return m_landscaper.get();
    case TerrainEditorMode::GROUNDS: return m_ground_converter.get();
    case TerrainEditorMode::RIVER:
    case TerrainEditorMode::LAKE:    return m_river_builder.get();
    case TerrainEditorMode::PAINT:   return m_painter.get();
    case TerrainEditorMode::OBJECTS: return this->IsSelecting() ? nullptr : m_placer.get();
    case TerrainEditorMode::VEHICLES:
    case TerrainEditorMode::RAILS:   return m_placer.get();
    case TerrainEditorMode::TREES:   return m_tree_painter.get();
    case TerrainEditorMode::GRASS:   return m_grass_painter.get();
    case TerrainEditorMode::ROADS:
    case TerrainEditorMode::RAILWAY: return m_road_builder.get();
    default:                         return nullptr;
    }
}

bool TerrainEditor::GetCursor(Ogre::Vector3& out_position) const
{
    out_position = m_cursor;
    return m_is_cursor_valid;
}

bool TerrainEditor::HandleMouseMoved(MouseState const& mouse)
{
    if (mouse.buttonDown(MB_Right))
        return false; // Look around, or zoom

    // The free camera would turn with every movement, but here the mouse is needed for pointing
    const bool can_zoom = App::GetCameraManager()->GetCurrentBehavior() != CameraManager::CAMERA_BEHAVIOR_FREE;
    if (App::GetGuiManager()->TerrainEditorWindow.IsHovered() || mouse.Z.rel == 0)
        return true;

    TerrainTool* tool = this->GetActiveTool();
    const float direction = mouse.Z.rel > 0 ? 1.f : -1.f;
    const bool ctrl = IsEitherKeyDown(KC_LCONTROL, KC_RCONTROL);
    const bool has_turnable = this->GetMode() == TerrainEditorMode::OBJECTS || this->GetMode() == TerrainEditorMode::VEHICLES
        || (this->GetMode() == TerrainEditorMode::RAILS && m_placer->IsRailInHand());
    if (this->IsSelecting())
        return !can_zoom;
    else if (has_turnable && !m_placer->IsRailSnapped() && IsEitherKeyDown(KC_LMENU, KC_RMENU))
        m_placer->RotateFinely(direction);
    else if (this->GetMode() == TerrainEditorMode::OBJECTS && ctrl)
        m_placer->height_offset += 0.25f * direction;
    else if (this->GetMode() == TerrainEditorMode::RAILS && ctrl && !m_placer->IsRailSnapped())
        m_placer->Rotate(direction);
    else if (has_turnable)
        tool->OnWheel(direction); // Rotates, zoom with the right mouse button held
    else if (tool && ctrl)
        tool->OnWheel(direction);
    else
        return !can_zoom;
    return true;
}

void TerrainEditor::UpdateToolMode(float dt)
{
    this->ClearSelectedObject();

    TerrainEditorInput input;
    ImGuiIO& io = ImGui::GetIO();
    const bool save_prompt = App::GetGuiManager()->TerrainEditorWindow.IsDialogOpen();
    if (!save_prompt && !io.WantCaptureMouse && !App::GetInputEngine()->getMouseState().buttonDown(MB_Right))
    {
        const ImVec2 mouse = io.MousePos / io.DisplaySize;
        const Ogre::Ray ray = App::GetCameraManager()->GetCamera()->getCameraToViewportRay(mouse.x, mouse.y);
        input.ray = ray;
        input.pixel_size = 2.f * std::tan(App::GetCameraManager()->GetCamera()->getFOVy().valueRadians() * 0.5f) / io.DisplaySize.y;
        const Ogre::TerrainGroup::RayResult result =
            App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->rayIntersects(ray);
        if (result.hit)
        {
            input.cursor = result.position;
            input.cursor_valid = true;
        }
        input.finish = ImGui::IsMouseClicked(2);
    }
    m_cursor = input.cursor;
    m_is_cursor_valid = input.cursor_valid;

    // A stroke must begin over the terrain, not on a window
    const bool mouse_down = ImGui::IsMouseDown(0);
    input.pressed = mouse_down && !m_was_mouse_down && input.cursor_valid;
    input.double_click = input.pressed && ImGui::IsMouseDoubleClicked(0);
    m_is_stroke_held = mouse_down && (m_is_stroke_held || input.pressed);
    m_was_mouse_down = mouse_down;
    input.held = m_is_stroke_held;
    input.shift = IsEitherKeyDown(KC_LSHIFT, KC_RSHIFT);
    input.alt = io.KeyAlt;

    this->GetActiveTool()->Update(input, dt);

    if (!save_prompt && !io.WantCaptureKeyboard && ImGui::IsKeyPressed(KC_DELETE, false))
    {
        if (this->GetActiveTool() == m_placer.get() && input.cursor_valid)
            m_placer->DeleteNearest(input.cursor);
        else if (this->GetActiveTool() == m_road_builder.get())
            m_road_builder->DeleteSelectedPiece();
        else if (this->GetActiveTool() == m_river_builder.get())
            m_river_builder->DeletePoint();
    }
}

/// Ctrl+Z, and Ctrl+Shift+Z to redo (Ctrl+Y leaves the editor)
void TerrainEditor::UpdateHistoryKeys()
{
    if (ImGui::GetIO().WantCaptureKeyboard // Ctrl+Z in a text field
        || App::GetGuiManager()->TerrainEditorWindow.IsDialogOpen()
        || !IsEitherKeyDown(KC_LCONTROL, KC_RCONTROL)
        || !App::GetInputEngine()->isKeyDownValueBounce(GetKeyLabelled(KC_Z)))
    {
        return;
    }
    if (IsEitherKeyDown(KC_LSHIFT, KC_RSHIFT))
        m_is_redo_requested = true;
    else
        m_is_undo_requested = true;
}

void TerrainEditor::HandleRequests()
{
    if (m_is_undo_requested || m_is_redo_requested || m_is_revert_requested
        || m_is_finish_road_requested)
    {
        if (TerrainTool* tool = this->GetActiveTool())
        {
            tool->EndStroke();
        }
    }
    if (m_is_water_requested)
    {
        if (!m_is_water_changing)
        {
            m_old_water = GetWater();
            m_is_water_changing = true;
        }
        this->SetWater(m_requested_water);
        if (m_is_water_finished)
        {
            m_history->Push(std::make_unique<WaterCommand>(*this, m_old_water, m_requested_water));
            m_is_water_changing = false;
        }
        m_is_water_requested = false;
    }
    if (m_is_undo_requested || m_is_redo_requested || m_is_revert_requested)
    {
        this->CommitTransform();
        if (m_is_undo_requested)
            m_history->Undo();
        if (m_is_redo_requested)
            m_history->Redo();
        if (m_is_revert_requested)
            m_history->RevertToSaved();
        m_road_builder->OnHistoryChanged();
        m_river_builder->OnHistoryChanged();
        if (!this->IsTreeSelected())
            m_selected_tree_id = -1; // Undone
        this->PruneGroup();
        for (TerrainSelection::RoadPiece& member : m_group->road_pieces) { member.segments = TerrainRoadBuilder::GetPieceSegments(member.handle); }
        this->TrackTransform();
        if (m_object_tracking && m_selected_object_id != TERRAINEDITOROBJECTID_INVALID)
        {
            App::GetGameContext()->GetPlayerCharacter()->setPosition(m_tracked_position); // Else the object is pulled back
        }
    }

    if (m_is_finish_road_requested)
        m_road_builder->FinishRoad();
    m_is_undo_requested = m_is_redo_requested = m_is_revert_requested = false;
    m_is_finish_road_requested = false;
}

void TerrainEditor::HandleSelectRequest()
{
    const Ogre::Vector2 screen_size(ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y);
    const bool only_objects = m_mode == TerrainEditorMode::OBJECTS;
    TerrainSelection selected = m_is_select_added ? this->GetSelection() : TerrainSelection();
    if (m_select_min != m_select_max)
    {
        const TerrainPicker::ScreenRectangle rectangle(m_select_min, m_select_max, screen_size);
        TerrainSelection found = TerrainPicker::PickInRectangle(rectangle, only_objects);
        if (!only_objects)
        {
            for (TerrainRiverBuilder::RiverPtr const& river : m_river_builder->GetWaters())
            {
                const std::vector<Ogre::Vector2> outline = TerrainRiverBuilder::GetOutline(river);
                Ogre::Vector2 middle = outline[outline.size() / 2];
                if (river->is_lake)
                {
                    middle = Ogre::Vector2::ZERO;
                    for (Ogre::Vector2 const& point : outline) { middle += point / static_cast<float>(outline.size()); }
                }
                const float height = App::GetGameContext()->GetTerrain()->getHeightAt(middle.x, middle.y);
                if (rectangle.Contains(Ogre::Vector3(middle.x, height, middle.y), /*height:*/0.5f)) { found.waters.push_back(river); }
            }
        }
        selected.Add(found);
        this->Select(selected);
        return;
    }

    const TerrainPick pick = TerrainPicker::Pick(m_select_min, screen_size, only_objects);
    if (m_is_select_added)
    {
        TerrainObjectManager* manager = App::GetGameContext()->GetTerrain()->getObjectManager();
        TerrainSelection clicked;
        if (pick.object_id != TERRAINEDITOROBJECTID_INVALID)
            clicked.objects.push_back({ manager->GetEditorObjects()[pick.object_id] });
        else if (pick.tree_id != -1)
        {
            TObjTreeInstance const& tree = manager->GetPaintedTrees().at(pick.tree_id).def;
            clicked.trees.push_back({ pick.tree_id, tree, tree });
        }
        else if (pick.road)
        {
            const TerrainRoadBuilder::Handle piece = { pick.road, TerrainRoadBuilder::GetPieceAt(pick.road, pick.position) };
            clicked.road_pieces.push_back({ piece, TerrainRoadBuilder::GetPieceSegments(piece) });
        }
        else if (!only_objects && pick.is_ground)
        {
            const TerrainRiverBuilder::RiverPtr river = m_river_builder->GetWaterAt(pick.position);
            if (river) { clicked.waters.push_back(river); }
        }
        if (clicked.GetCount() == 0)
            return; // Keep the others
        selected.Toggle(clicked);
        this->Select(selected);
    }
    else if (pick.tree_id != -1)
        this->SelectTree(pick.tree_id);
    else if (pick.road) // Has its own tool, which can do more than move it
    {
        this->SetMode(ProceduralManager::IsRailway(pick.road) ? TerrainEditorMode::RAILWAY : TerrainEditorMode::ROADS);
        m_road_builder->SelectPieceAt(pick.road, pick.position);
        m_was_mouse_down = true; // This click is used up
    }
    else if (!only_objects && pick.is_ground && (m_river_builder->IsRiverAt(pick.position) || m_river_builder->IsLakeAt(pick.position))) // Same
    {
        this->SetMode(m_river_builder->IsRiverAt(pick.position) ? TerrainEditorMode::RIVER : TerrainEditorMode::LAKE);
        m_river_builder->SelectAt(pick.position);
        m_was_mouse_down = true;
    }
    else
        this->SetSelectedObjectByID(pick.object_id); // Nothing there: deselect
}

void TerrainEditor::UpdateInputEvents(float dt)
{
    this->UpdateHistoryKeys();
    this->HandleRequests(); // From the GUI and keyboard

    // Rebuilding the vegetation is too slow to do while the ground is being shaped
    if (!m_is_stroke_held)
    {
        if (m_history->GetStateId() != m_actor_places_state)
        {
            m_actor_places_state = m_history->GetStateId();
            App::GetGameContext()->GetTerrain()->getObjectManager()->UpdateActorPlaces();
        }
        const std::vector<RoadFootprint::Area> changed_areas = m_sculptor->TakeChangedAreas();
        if (!changed_areas.empty())
        {
            App::GetGameContext()->GetTerrain()->getProceduralManager()->updateJunctions();
            App::GetGameContext()->GetTerrain()->getObjectManager()->ReloadVegetation(changed_areas);
        }
    }

    if (this->GetActiveTool())
    {
        this->UpdateToolMode(dt);
        App::GetGameContext()->GetCharacterFactory()->Update(dt);
        if (IsTogglePressed())
        {
            App::GetGameContext()->PushMessage(MSG_EDI_LEAVE_TERRN_EDITOR_REQUESTED);
        }
        return;
    }

    auto& object_list = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();

    m_is_cursor_valid = false;
    if (m_mode == TerrainEditorMode::OBJECTS) { m_placer->Deactivate(); } // The object may just have been put away

    if (m_is_select_requested)
    {
        m_is_select_requested = false;
        this->HandleSelectRequest();
        if (!this->IsSelecting())
            return; // A tool has taken over
    }
    if (ImGui::IsMouseClicked(2) && !ImGui::GetIO().WantCaptureMouse)
    {
        this->ClearSelectedObject();
    }
    if (m_selected_object_id != -1)
    {
        m_last_object_name = object_list[m_selected_object_id]->name;
    }
    if (App::GetInputEngine()->getEventBoolValueBounce(EV_COMMON_ENTER_OR_EXIT_TRUCK))
    {
        if (!this->HasSelection())
        {
            // Select nearest object
            Vector3 ref_pos = App::GetCameraManager()->GetCurrentBehavior() == CameraManager::CAMERA_BEHAVIOR_FREE 
                              ? App::GetCameraManager()->GetCameraNode()->getPosition()
                              : App::GetGameContext()->GetPlayerCharacter()->getPosition();
            float min_dist = std::numeric_limits<float>::max();
            TerrainEditorObjectID_t nearest = TERRAINEDITOROBJECTID_INVALID;
            for (int i = 0; i < (int)object_list.size(); i++)
            {
                float dist = ref_pos.squaredDistance(object_list[i]->getPosition());
                if (dist < min_dist)
                {
                    nearest = i;
                    min_dist = dist;
                }
            }
            this->SetSelectedObjectByID(nearest);
        }
        else
        {
            this->ClearSelectedObject();
        }
    }
    else if (App::GetInputEngine()->getEventBoolValueBounce(EV_COMMON_RESPAWN_LAST_TRUCK) &&
            m_last_object_name != "")
    {
        Vector3 pos = App::GetGameContext()->GetPlayerCharacter()->getPosition();

        const size_t count = object_list.size();
        m_placer->PlaceObject(m_last_object_name, pos, Vector3::ZERO); // Reports errors
        if (object_list.size() > count)
        {
            App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_REPLY, _L("Spawned object at position: ") + String("x: ") + TOSTRING(pos.x) + String("z: ") + TOSTRING(pos.z), "world.png");
        }
    }
    else if (App::GetInputEngine()->getEventBoolValueBounce(EV_COMMON_ENTER_NEXT_TRUCK, 0.25f))
    {
        if (object_list.size() > 0)
        {
            TerrainEditorObjectID_t i = (m_selected_object_id + 1 + (int)object_list.size()) % object_list.size();
            this->SetSelectedObjectByID(i);
        }
    }
    else if (App::GetInputEngine()->getEventBoolValueBounce(EV_COMMON_ENTER_PREVIOUS_TRUCK, 0.25f))
    {
        if (object_list.size() > 0)
        {
            TerrainEditorObjectID_t i = (m_selected_object_id - 1 + (int)object_list.size()) % object_list.size();
            this->SetSelectedObjectByID(i);
        }
    }
    if (App::GetInputEngine()->getEventBoolValueBounce(EV_COMMON_RESCUE_TRUCK))
    {
        std::string axis = _L("ry");
        if (m_rotation_axis == 0)
        {
            axis = _L("ry");
            m_rotation_axis = 1;
        }
        else if (m_rotation_axis == 1)
        {
            axis = _L("rz");
            m_rotation_axis = 2;
        }
        else if (m_rotation_axis == 2)
        {
            axis = _L("rx");
            m_rotation_axis = 0;
        }
        std::string ssmsg = _L("Rotating: ") + axis;
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_NOTICE, ssmsg, "information.png");
    }
    if (App::GetInputEngine()->isKeyDownValueBounce(KC_SPACE))
    {
        m_object_tracking = !m_object_tracking;
        if (m_object_tracking && m_selected_object_id != TERRAINEDITOROBJECTID_INVALID)
        {
            App::GetGameContext()->GetPlayerCharacter()->setPosition(object_list[m_selected_object_id]->getPosition()); // Else the object would come to the player
        }
        std::string ssmsg = m_object_tracking ? _L("Enabled object tracking") : _L("Disabled object tracking");
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_NOTICE, ssmsg, "information.png");
    }
    if (m_selected_object_id != -1 && App::GetInputEngine()->getEventBoolValueBounce(EV_COMMON_RESET_TRUCK))
    {
        object_list[m_selected_object_id]->setPosition(object_list[m_selected_object_id]->initial_position);
        object_list[m_selected_object_id]->setRotation(object_list[m_selected_object_id]->initial_rotation);
    }
    bool moved_by_keys = false;
    if (m_selected_object_id != -1 && App::GetCameraManager()->GetCurrentBehavior() != CameraManager::CAMERA_BEHAVIOR_FREE)
    {
        Vector3 translation = Vector3::ZERO;
        float rotation = 0.0f;

        if (App::GetInputEngine()->getEventBoolValue(EV_TRUCK_STEER_LEFT))
        {
            rotation += 2.0f;
        }
        else if (App::GetInputEngine()->getEventBoolValue(EV_TRUCK_STEER_RIGHT))
        {
            rotation -= 2.0f;
        }
        if (App::GetInputEngine()->getEventBoolValue(EV_TRUCK_ACCELERATE))
        {
            translation.y += 0.5f;
        }
        else if (App::GetInputEngine()->getEventBoolValue(EV_TRUCK_BRAKE))
        {
            translation.y -= 0.5f;
        }
        if (App::GetInputEngine()->getEventBoolValue(EV_CHARACTER_FORWARD))
        {
            translation.x += 0.5f;
        }
        else if (App::GetInputEngine()->getEventBoolValue(EV_CHARACTER_BACKWARDS))
        {
            translation.x -= 0.5f;
        }
        if (App::GetInputEngine()->getEventBoolValue(EV_CHARACTER_SIDESTEP_RIGHT))
        {
            translation.z += 0.5f;
        }
        else if (App::GetInputEngine()->getEventBoolValue(EV_CHARACTER_SIDESTEP_LEFT))
        {
            translation.z -= 0.5f;
        }

        if (translation != Vector3::ZERO || rotation != 0.0f)
        {
            moved_by_keys = true;
            float scale = App::GetInputEngine()->isKeyDown(KC_LMENU) ? 0.1f : 1.0f;
            scale *= App::GetInputEngine()->isKeyDown(KC_LSHIFT) ? 3.0f : 1.0f;
            scale *= App::GetInputEngine()->isKeyDown(KC_LCONTROL) ? 10.0f : 1.0f;

            Ogre::Vector3 new_position = object_list[m_selected_object_id]->getPosition();
            new_position += translation * scale * dt;
            object_list[m_selected_object_id]->setPosition(new_position);

            Ogre::Vector3 new_rotation = object_list[m_selected_object_id]->getRotation();
            new_rotation[m_rotation_axis] += rotation * scale * dt;
            object_list[m_selected_object_id]->setRotation(new_rotation);

            if (m_object_tracking)
            {
                App::GetGameContext()->GetPlayerCharacter()->setPosition(new_position);
            }
        }
        else if (m_object_tracking && App::GetGameContext()->GetPlayerCharacter()->getPosition() != object_list[m_selected_object_id]->getPosition())
        {
            object_list[m_selected_object_id]->setPosition(App::GetGameContext()->GetPlayerCharacter()->getPosition());
        }
    }
    else
    {
        App::GetGameContext()->GetCharacterFactory()->Update(dt);
    }    

    if (this->HasSelection() && !ImGui::GetIO().WantCaptureKeyboard
        && (App::GetInputEngine()->getEventBoolValueBounce(EV_COMMON_REMOVE_CURRENT_TRUCK) || ImGui::IsKeyPressed(KC_DELETE, false)))
    {
        this->DeleteSelection();
    }

    // One undo step per drag or key press
    if (!moved_by_keys && !ImGui::IsMouseDown(0))
    {
        this->CommitTransform();
    }

    if (IsTogglePressed())
    {
        App::GetGameContext()->PushMessage(MSG_EDI_LEAVE_TERRN_EDITOR_REQUESTED);
    }
}

void TerrainEditor::WriteSeparateOutputFile()
{
    // FIXME: This code was originally removed in favor of `TObjFileFormat::WriteToStream()`
    //  but later brought back due to bugs - there is duplication.
    // ====================================================================================


    const char* filename = "editor_out.log";
    std::string editor_logpath = PathCombine(App::sys_logs_dir->getStr(), filename);
    try
    {
        Ogre::DataStreamPtr stream
            = Ogre::ResourceGroupManager::getSingleton().createResource(
                editor_logpath, RGN_CONFIG, /*overwrite=*/true);

        for (auto object : App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects())
        {
            SceneNode* sn = object->static_object_node;
            if (sn != nullptr)
            {
                String pos = StringUtil::format("%8.3f, %8.3f, %8.3f", object->position.x, object->position.y, object->position.z);
                String rot = StringUtil::format("% 6.1f, % 6.1f, % 6.1f", object->rotation.x, object->rotation.y, object->rotation.z);

                String line = pos + ", " + rot + ", " + object->name + "\n";
                stream->write(line.c_str(), line.length());
            }
        }

        // Export procedural roads
        int num_roads = App::GetGameContext()->GetTerrain()->getProceduralManager()->getNumObjects();
        for (int i = 0; i < num_roads; i++)
        {
            ProceduralObjectPtr obj = App::GetGameContext()->GetTerrain()->getProceduralManager()->getObject(i);
            int num_points = obj->getNumPoints();
            if (num_points > 0)
            {
                stream->write("\nbegin_procedural_roads\n", 24);
                for (int j = 0; j < num_points; j++)
                {
                    ProceduralPointPtr point = obj->getPoint(j);
                    std::string type_str;
                    switch (point->type)
                    {
                    case RoadType::ROAD_AUTOMATIC: type_str = "auto"; break;
                    case RoadType::ROAD_FLAT: type_str = "flat"; break;
                    case RoadType::ROAD_LEFT: type_str = "left"; break;
                    case RoadType::ROAD_RIGHT: type_str = "right"; break;
                    case RoadType::ROAD_BOTH: type_str = "both"; break;
                    case RoadType::ROAD_BRIDGE: type_str = (point->pillartype == 1) ? "bridge" : "bridge_no_pillars"; break;
                    case RoadType::ROAD_MONORAIL: type_str = (point->pillartype == 2) ? "monorail" : "monorail2"; break;
                    case RoadType::ROAD_RAIL:
                    case RoadType::ROAD_RAIL_BRIDGE: type_str = point->has_transitions ? "rail_transitions" : "rail"; break;
                    }

                    Ogre::Matrix3 point_rot_matrix;
                    point->rotation.ToRotationMatrix(point_rot_matrix);
                    Ogre::Radian yaw, pitch, roll;
                    point_rot_matrix.ToEulerAnglesYXZ(yaw, pitch, roll);

                    std::string line = fmt::format(
                        "\t{:13f}, {:13f}, {:13f}, 0, {:13f}, 0, {:13f}, {:13f}, {:13f}, {}\n",
                        point->position.x, point->position.y, point->position.z,
                        yaw.valueDegrees(),
                        point->width, point->bwidth, point->bheight, type_str);
                    stream->write(line.c_str(), line.length());
                }
                stream->write("end_procedural_roads\n", 21);
            }
        }
    }
    catch (std::exception& e)
    {
        RoR::LogFormat("[RoR|MapEditor]"
            "Error saving file '%s' (resource group '%s'), message: '%s'",
            filename, RGN_CONFIG, e.what());
    }
}

static const char* SAVE_RESOURCE_GROUP = "TerrainEditorSaveRG";

bool TerrainEditor::SaveChanges()
{
    if (TerrainTool* tool = this->GetActiveTool())
    {
        tool->EndStroke();
    }
    this->CommitTransform();

    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    const bool is_in_place = !m_is_save_as_requested && !m_project_entry && !this->IsReadOnly();
    const bool saved = is_in_place
        ? this->SaveIntoResourceGroup(terrain->getTerrainFileResourceGroup(), terrain->getCacheEntry()->fname)
        : this->SaveAsProject();
    m_is_save_as_requested = false;

    if (saved)
    {
        const std::string message = m_project_name.empty()
            ? _L("Terrain files have been updated")
            : fmt::format(fmt::runtime(_L("Saved as project '{}', load it from the terrain selector")), m_project_name);
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_NOTICE, message);
    }
    return saved;
}

CacheEntryPtr TerrainEditor::GetSavedEntry() const
{
    return m_project_entry ? m_project_entry : App::GetGameContext()->GetTerrain()->getCacheEntry();
}

bool TerrainEditor::IsReadOnly() const
{
    return this->GetSavedEntry()->resource_bundle_type != "FileSystem";
}

TerrainPackage TerrainEditor::CollectPackage()
{
    CacheEntryPtr entry = this->GetSavedEntry();
    return CollectTerrainPackage(entry->resource_bundle_path, entry->resource_bundle_type);
}

bool TerrainEditor::Export(TerrainExportRequest const& request)
{
    const std::string title = _LC("TerrainEditor", "Export map as ZIP");
    const std::string zip_path = PathCombine(PathCombine(App::sys_user_dir->getStr(), "mods"), request.filename);

    // The map or one of its vehicles may be from the file which is about to be replaced
    bool is_in_use = App::GetGameContext()->GetTerrain()->getCacheEntry()->resource_bundle_path == zip_path;
    for (ActorPtr& actor : App::GetGameContext()->GetActorManager()->GetActors())
    {
        is_in_use |= actor->getUsedActorEntry() && actor->getUsedActorEntry()->resource_bundle_path == zip_path;
    }
    if (is_in_use)
    {
        App::GetGuiManager()->ShowMessageBox(title.c_str(), _LC("TerrainEditor", "This file is in use at the moment. Choose another name."));
        return false;
    }

    if (m_history->HasUnsavedChanges())
    {
        if (this->IsReadOnly())
        {
            m_new_project_name = request.filename.substr(0, request.filename.rfind('.'));
        }
        if (!this->SaveChanges())
        {
            App::GetGuiManager()->ShowMessageBox(title.c_str(), _LC("TerrainEditor", "The map could not be saved, so nothing was exported. See the console for details."));
            return false;
        }
    }

    const TerrainPackage package = this->CollectPackage();
    std::vector<std::string> problems;
    App::GetCacheSystem()->ForgetBundle(zip_path);
    CreateFolder(PathCombine(App::sys_user_dir->getStr(), "mods"));
    const bool written = WriteTerrainPackage(package, request, zip_path, problems);
    if (FileExists(zip_path))
    {
        App::GetCacheSystem()->ParseSingleZip(zip_path); // Available without a restart
    }

    for (TerrainPackage::Problem const& problem : package.problems)
    {
        problems.push_back(problem.text);
    }
    std::string text = written
        ? fmt::format(fmt::runtime(_LC("TerrainEditor", "The map was packed into '{}'.")), zip_path)
        : std::string(_LC("TerrainEditor", "The ZIP file could not be written."));
    const size_t max_lines = 12;
    for (size_t i = 0; i < std::min(problems.size(), max_lines); i++)
    {
        text += (i == 0 ? "\n\n- " : "\n- ") + problems[i];
    }
    if (problems.size() > max_lines)
    {
        text += fmt::format("\n... +{}", problems.size() - max_lines);
    }
    for (std::string const& problem : problems)
    {
        LOG("[RoR|TerrainEditor] Export: " + problem);
    }
    App::GetGuiManager()->ShowMessageBox(title.c_str(), text.c_str());
    return written;
}

void TerrainEditor::ShowObject(std::string const& instance_name)
{
    TerrainEditorObjectPtrVec const& objects = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();
    for (int i = 0; i < static_cast<int>(objects.size()); i++)
    {
        if (objects[i]->instance_name != instance_name)
            continue;

        this->SetMode(TerrainEditorMode::SELECT);
        this->SetSelectedObjectByID(i);
        App::GetCameraManager()->StartFreeCamera();
        const TerrainEditorBox bounds = TerrainPicker::GetObjectBox(objects[i]);
        const float distance = std::max(10.f, static_cast<float>(bounds.box.getSize().length()) * 1.5f);
        const Vector3 target = objects[i]->getPosition();
        App::GetCameraManager()->GetCameraNode()->setPosition(target + Vector3(0.f, 0.5f, 0.8f) * distance);
        App::GetCameraManager()->GetCameraNode()->lookAt(target, Ogre::Node::TS_WORLD);
        return;
    }
}

bool TerrainEditor::SaveIntoResourceGroup(std::string const& resource_group, std::string const& terrn2_filename)
{
    const bool heights_changed = m_sculptor->HasUnsavedHeights();
    if (heights_changed || !m_painter->GetUnsavedMaps().empty())
    {
        if (!WriteTerrainData(resource_group, heights_changed, m_painter->GetUnsavedMaps()))
            return false;

        m_sculptor->MarkSaved();
        m_painter->MarkSaved();
    }

    if (m_is_water_unsaved)
    {
        if (!WriteWater(resource_group, terrn2_filename, GetWater().exists, GetWater().height))
            return false;

        m_is_water_unsaved = false;
    }

    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    if (!objects->GetGrass().Save(resource_group) || !this->WriteEditsToTobjFiles(resource_group) || !m_river_builder->Save(resource_group, terrn2_filename))
        return false;

    // The .tobj file for new content must be listed in the .terrn2
    TObjDocumentPtr editor_tobj = objects->GetTobjCache()[objects->GetEditorTobjIndex()];
    if ((!editor_tobj->objects.empty() || !editor_tobj->tree_instances.empty() || !editor_tobj->proc_objects.empty()
            || !editor_tobj->vehicles.empty() || !editor_tobj->grass.empty())
        && !RegisterTObjFile(resource_group, terrn2_filename, editor_tobj->document_name))
    {
        return false;
    }

    m_history->MarkSaved();
    return true;
}

bool TerrainEditor::SaveAsProject()
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    const bool is_new = !m_project_entry || m_is_save_as_requested;
    CacheEntryPtr project = m_project_entry;
    const CacheEntryPtr source = this->GetSavedEntry(); // Has the changes saved so far
    std::string name = m_project_name;
    if (is_new)
    {
        // Same naming as 'terrain_project_importer.as'
        const bool named = !m_new_project_name.empty();
        std::string base = named ? m_new_project_name : terrain->getTerrainName() + " [project";
        std::replace_if(base.begin(), base.end(),
            [](char c) { return std::string("\"\\/:%*<>|? ").find(c) != std::string::npos; }, '_');
        name = named ? base : base + "]";
        for (int number = 2; FolderExists(PathCombine(App::sys_projects_dir->getStr(), name)); number++)
        {
            name = named ? fmt::format("{}_{}", base, number) : fmt::format("{}{}]", base, number);
        }

        CreateProjectRequest request;
        request.cpr_type = CreateProjectRequestType::DEFAULT;
        request.cpr_name = name;
        request.cpr_source_entry = source;
        project = App::GetCacheSystem()->CreateProject(&request);
    }

    if (!project)
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_ERROR,
            fmt::format(fmt::runtime(_L("Could not create the terrain project '{}'")), name));
        return false;
    }

    // The loaded terrain keeps its own resource group. Unload the project's, so loading it later reads the new files.
    const std::string project_path = project->resource_bundle_path;
    App::GetCacheSystem()->UnLoadResource(project);

    bool saved = false;
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    try
    {
        resources.createResourceGroup(SAVE_RESOURCE_GROUP, /*inGlobalPool:*/false);
        resources.addResourceLocation(project_path, "FileSystem", SAVE_RESOURCE_GROUP, /*recursive:*/false, /*readOnly:*/false);

        if (!is_new || RenameTerrainProject(SAVE_RESOURCE_GROUP, source->fname, name))
        {
            m_project_name = name;
            m_project_entry = project;
            RememberRecentTerrain(project);
            saved = this->SaveIntoResourceGroup(SAVE_RESOURCE_GROUP, name + ".terrn2");
        }
    }
    catch (...)
    {
        RoR::HandleGenericException("Saving terrain project", HANDLEGENERICEXCEPTION_CONSOLE);
    }

    if (resources.resourceGroupExists(SAVE_RESOURCE_GROUP))
    {
        resources.destroyResourceGroup(SAVE_RESOURCE_GROUP);
    }
    return saved;
}

bool TerrainEditor::WriteEditsToTobjFiles(std::string const& resource_group)
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();

    // Assert on Debug, minimize harm on Release
    ROR_ASSERT(terrain);
    if (!terrain)
    {
        return false;
    }

    TerrainObjectManager* objects = terrain->getObjectManager();
    const int editor_index = objects->GetEditorTobjIndex();
    TObjDocumentPtr editor_tobj = objects->GetTobjCache()[editor_index];

    // Roads made, removed or restored with the road builder
    ProceduralManagerPtr roads = terrain->getProceduralManager();
    auto is_on_terrain = [&roads](ProceduralObjectPtr const& road)
    {
        for (int i = 0; i < roads->getNumObjects(); i++)
        {
            if (roads->getObject(i) == road)
                return true;
        }
        return false;
    };
    for (TObjDocumentPtr const& tobj : objects->GetTobjCache())
    {
        tobj->tree_instances.clear();
        tobj->grass.erase(std::remove_if(tobj->grass.begin(), tobj->grass.end(),
            [objects](TObjGrass const& grass) { return TerrainGrass::IsPainted(grass) && objects->GetGrass().GetFields().count(grass.material_name) != 0; }),
            tobj->grass.end());
        tobj->proc_objects.erase(std::remove_if(tobj->proc_objects.begin(), tobj->proc_objects.end(),
            [&is_on_terrain](ProceduralObjectPtr const& road) { return road->getNumPoints() < 2 && !is_on_terrain(road); }),
            tobj->proc_objects.end());
    }
    for (ProceduralObjectPtr const& road : m_road_builder->GetEditedRoads())
    {
        const bool listed = std::any_of(objects->GetTobjCache().begin(), objects->GetTobjCache().end(),
            [&road](TObjDocumentPtr const& tobj)
            {
                return std::find(tobj->proc_objects.begin(), tobj->proc_objects.end(), road) != tobj->proc_objects.end();
            });
        if (!listed && is_on_terrain(road))
        {
            editor_tobj->proc_objects.push_back(road);
        }
    }
    for (auto const& tree : objects->GetPaintedTrees())
    {
        editor_tobj->tree_instances.push_back(tree.second.def);
    }
    for (TObjGrass const& grass : objects->GetGrass().GetLines())
    {
        editor_tobj->grass.push_back(grass);
    }

    bool saved = true;
    // Loop over TOBJ files in cache, update editable elements and serialize.
    for (size_t i = 0; i < terrain->getObjectManager()->GetTobjCache().size(); i++)
    {
        // Dump original elements and rebuild them from live data.
        TObjDocumentPtr tobj = terrain->getObjectManager()->GetTobjCache()[i];
        tobj->objects.clear();
        tobj->vehicles.clear();
        for (TerrainEditorObjectPtr& src : terrain->getObjectManager()->GetEditorObjects())
        {
            if (src->tobj_cache_id == i)
            {
                if (src->special_object_type == TObjSpecialObject::NONE)
                {
                    TObjEntry dst;
                    strncpy(dst.odef_name, src->name.c_str(), TObj::STR_LEN);
                    strncpy(dst.instance_name, src->instance_name.c_str(), TObj::STR_LEN);
                    strncpy(dst.type, src->type.c_str(), TObj::STR_LEN);
                    dst.rendering_distance = src->rendering_distance;
                    dst.clears_vegetation = src->clears_vegetation;
                    dst.position = src->position;
                    dst.rotation = src->rotation;
                    dst.comments = src->tobj_comments;

                    tobj->objects.push_back(dst);
                }
                else
                {
                    TObjVehicle dst;
                    strncpy(dst.name, src->name.c_str(), TObj::STR_LEN);
                    dst.position = src->position;
                    dst.tobj_rotation = src->rotation;
                    dst.type = src->special_object_type;
                    dst.is_on_surface = src->is_on_surface;
                    dst.comments = src->tobj_comments;

                    tobj->vehicles.push_back(dst);
                }
            }
        }

        tobj->objects.insert(tobj->objects.end(), tobj->unavailable_objects.begin(), tobj->unavailable_objects.end());

        try
        {
            Ogre::DataStreamPtr stream
                = Ogre::ResourceGroupManager::getSingleton().createResource(
                    tobj->document_name, resource_group, /*overwrite=*/true);
            TObj::WriteToStream(tobj, stream);
        }
        catch (...)
        {
            RoR::HandleGenericException(
                fmt::format("Error saving file '{}' to resource group '{}'",
                    tobj->document_name, resource_group), HANDLEGENERICEXCEPTION_CONSOLE);
            saved = false;
        }
    }
    return saved;
}

static void TurnObject(TerrainEditorObjectPtr const& object, Ogre::Quaternion const& world_delta, Ogre::Vector3 const& start_rotation)
{
    // Static objects always use X*Y*Z, only preloaded actors honour 'rot_yxz'
    const bool yxz = object->special_object_type != TObjSpecialObject::NONE
        && App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjectFlagRotYXZ(object);

    Ogre::Quaternion orientation = world_delta * TObjParser::CalcRotation(start_rotation, yxz);
    orientation.normalise();
    Ogre::Matrix3 matrix;
    orientation.ToRotationMatrix(matrix);
    Ogre::Radian a, b, c;
    if (yxz)
    {
        matrix.ToEulerAnglesYXZ(a, b, c); // yaw, pitch, roll
        object->setRotation(Ogre::Vector3(b.valueDegrees(), a.valueDegrees(), c.valueDegrees()));
    }
    else
    {
        matrix.ToEulerAnglesXYZ(a, b, c);
        object->setRotation(Ogre::Vector3(a.valueDegrees(), b.valueDegrees(), c.valueDegrees()));
    }
}

void TerrainEditor::RotateSelection(Ogre::Quaternion const& world_delta, Ogre::Vector3 const& start_rotation)
{
    if (this->IsGroupSelected())
    {
        for (TerrainSelection::Object const& member : m_group->objects)
        {
            member.object->setPosition(m_tracked_group_middle + world_delta * (member.tracked_position - m_tracked_group_middle));
            TurnObject(member.object, world_delta, member.tracked_rotation);
        }
        for (TerrainSelection::Tree& member : m_group->trees)
        {
            const Ogre::Vector3 offset(member.tracked.x - m_tracked_group_middle.x, 0.f, member.tracked.z - m_tracked_group_middle.z);
            const Ogre::Vector3 place = m_tracked_group_middle + world_delta * offset;
            member.placed.x = place.x;
            member.placed.z = place.z;
            member.placed.yaw = member.tracked.yaw + world_delta.getYaw().valueDegrees();
        }
        this->PlaceTrees(/*is_final:*/false);
        return;
    }
    if (this->IsTreeSelected())
    {
        const Ogre::Vector3 position = this->GetSelectionPosition();
        m_tree_painter->MoveTree(m_selected_tree_id, position.x, position.z, start_rotation.y + world_delta.getYaw().valueDegrees());
        return;
    }
    if (m_selected_object_id == TERRAINEDITOROBJECTID_INVALID)
    {
        return;
    }
    TurnObject(this->FetchSelectedObject(), world_delta, start_rotation);
}

void TerrainEditor::MoveSelection(Ogre::Vector3 const& position)
{
    if (this->IsGroupSelected())
    {
        for (TerrainSelection::Object const& member : m_group->objects) { member.object->setPosition(position + member.tracked_position - m_tracked_group_middle); }
        for (TerrainSelection::Tree& member : m_group->trees)
        {
            member.placed.x = position.x + member.tracked.x - m_tracked_group_middle.x;
            member.placed.z = position.z + member.tracked.z - m_tracked_group_middle.z;
        }
        this->PlaceTrees(/*is_final:*/false);
        m_group_middle = position;
        return;
    }
    if (this->IsTreeSelected())
    {
        m_tree_painter->MoveTree(m_selected_tree_id, position.x, position.z, this->GetSelectionRotation().y);
        return;
    }
    if (m_selected_object_id == TERRAINEDITOROBJECTID_INVALID)
    {
        return;
    }
    this->FetchSelectedObject()->setPosition(position);
    if (m_object_tracking)
    {
        App::GetGameContext()->GetPlayerCharacter()->setPosition(position);
    }
}

/// @param is_final Else they're still being dragged
void TerrainEditor::PlaceTrees(bool is_final)
{
    static const size_t MAX_DRAGGED = 30; // More than that is too slow in every frame, only their boxes are shown

    if (!is_final && m_group->trees.size() > MAX_DRAGGED)
        return;

    auto const& painted_trees = App::GetGameContext()->GetTerrain()->getObjectManager()->GetPaintedTrees();
    for (TerrainSelection::Tree const& member : m_group->trees)
    {
        TObjTreeInstance const& placed = member.placed;
        const bool is_moved = placed.x != member.tracked.x || placed.z != member.tracked.z || placed.yaw != member.tracked.yaw;
        if (painted_trees.count(member.id) == 0 || (is_final && !is_moved && painted_trees.at(member.id).def.collision_mesh == member.tracked.collision_mesh))
            continue;

        m_tree_painter->MoveTree(member.id, placed.x, placed.z, placed.yaw);
        if (is_final) { m_tree_painter->FinishMove(member.id, member.tracked); }
    }
}

void TerrainEditor::DockSelection(Ogre::Vector3 const& start_rotation, bool is_wanted)
{
    const TerrainEditorObjectPtr object = this->IsTreeSelected() ? TERRAINEDITOROBJECTPTR_NULL : this->FetchSelectedObject();
    if (object == TERRAINEDITOROBJECTPTR_NULL)
        return;

    const bool is_vehicle = object->special_object_type != TObjSpecialObject::NONE;
    if (is_vehicle && !m_is_on_rails)
        return;

    if (object->rotation != start_rotation) { object->setRotation(start_rotation); }
    if (is_wanted && is_vehicle) { m_placer->SnapVehicle(object); }
    if (is_wanted && !is_vehicle) { m_placer->DockSurface(object); }
}

void TerrainEditor::ClearSelectedObject()
{
    this->SetSelectedObjectByID(TERRAINEDITOROBJECTID_INVALID);
}

void TerrainEditor::SetSelectedObjectByID(TerrainEditorObjectID_t id)
{
    if (m_selected_tree_id != -1)
    {
        this->CommitTransform();
        m_selected_tree_id = -1;
    }
    if (this->IsGroupSelected())
    {
        this->CommitTransform();
        *m_group = TerrainSelection();
        this->UpdateHighlight();
    }

    // Do nothing if already selected.
    if (id == m_selected_object_id)
    {
        return;
    }

    this->CommitTransform();
    m_selected_object_id = id;
    this->TrackTransform();
    this->UpdateHighlight();

    if (id == TERRAINEDITOROBJECTID_INVALID)
    {
        return; // Nothing more to do.
    }

    // Notify user
    auto& object_list = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();
    String ssmsg = _L("Selected object: [") + TOSTRING(m_selected_object_id) + "/" + TOSTRING(object_list.size()) + "] (" + object_list[m_selected_object_id]->name + ")";
    App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_NOTICE, ssmsg, "information.png");
    if (m_object_tracking)
    {
        App::GetGameContext()->GetPlayerCharacter()->setPosition(object_list[m_selected_object_id]->getPosition());
    }

    // If setting special object, make sure the actor instance exists, otherwise spawn it again.
    const TerrainEditorObjectPtr object = this->FetchSelectedObject();
    ROR_ASSERT(object != TERRAINEDITOROBJECTPTR_NULL);
    if (object != TERRAINEDITOROBJECTPTR_NULL && object->special_object_type != TObjSpecialObject::NONE)
    {
        App::GetGameContext()->GetTerrain()->getObjectManager()->SpawnSinglePredefinedActor(object);
    }
}

std::vector<TerrainEditorObjectPtr> TerrainEditor::GetSelectedObjects()
{
    std::vector<TerrainEditorObjectPtr> objects;
    for (TerrainSelection::Object const& member : m_group->objects) { objects.push_back(member.object); }
    if (m_selected_object_id != TERRAINEDITOROBJECTID_INVALID) { objects.push_back(this->FetchSelectedObject()); }
    return objects;
}

void TerrainEditor::SetSelectionClearsVegetation(bool clears_vegetation)
{
    this->CommitTransform();
    m_placer->SetClearsVegetation(this->GetSelectedObjects(), clears_vegetation);
}

TerrainSelection TerrainEditor::GetSelection()
{
    TerrainSelection selection = *m_group;
    if (m_selected_object_id != TERRAINEDITOROBJECTID_INVALID) { selection.objects.push_back({ this->FetchSelectedObject() }); }
    if (this->IsTreeSelected())
    {
        TObjTreeInstance const& tree = App::GetGameContext()->GetTerrain()->getObjectManager()->GetPaintedTrees().at(m_selected_tree_id).def;
        selection.trees.push_back({ m_selected_tree_id, tree, tree });
    }
    return selection;
}

void TerrainEditor::Select(TerrainSelection const& selection)
{
    TerrainObjectManager* manager = App::GetGameContext()->GetTerrain()->getObjectManager();
    this->ClearSelectedObject();
    if (selection.GetCount() == 1 && !selection.objects.empty())
    {
        TerrainEditorObjectPtrVec const& list = manager->GetEditorObjects();
        this->SetSelectedObjectByID(static_cast<TerrainEditorObjectID_t>(std::find(list.begin(), list.end(), selection.objects[0].object) - list.begin()));
        return;
    }
    if (selection.GetCount() == 1 && !selection.trees.empty())
    {
        this->SelectTree(selection.trees[0].id);
        return;
    }

    *m_group = selection;
    this->PruneGroup(); // Finishing the old selection may have cleared trees
    for (TerrainSelection::Object const& member : m_group->objects)
    {
        if (member.object->special_object_type != TObjSpecialObject::NONE) { manager->SpawnSinglePredefinedActor(member.object); }
    }
    this->TrackTransform();
    this->UpdateHighlight();
}

bool TerrainEditor::IsGroupSelected() const
{
    return m_group->GetCount() > 0;
}

bool TerrainEditor::CanMoveSelection() const
{
    return this->HasSelection() && (!this->IsGroupSelected() || m_group->CanMove());
}

void TerrainEditor::SelectTree(int id)
{
    if (id == m_selected_tree_id)
        return;

    this->ClearSelectedObject();
    m_selected_tree_id = id;
    this->TrackTransform();
}

bool TerrainEditor::IsTreeSelected() const
{
    return m_selected_tree_id != -1
        && App::GetGameContext()->GetTerrain()->getObjectManager()->GetPaintedTrees().count(m_selected_tree_id) != 0;
}

bool TerrainEditor::HasSelection() const
{
    return m_selected_object_id != TERRAINEDITOROBJECTID_INVALID || this->IsTreeSelected() || this->IsGroupSelected();
}

std::string TerrainEditor::GetSelectionName()
{
    if (this->IsTreeSelected())
    {
        return m_tree_painter->GetTreeName(App::GetGameContext()->GetTerrain()->getObjectManager()->GetPaintedTrees().at(m_selected_tree_id).def.mesh);
    }
    if (this->IsGroupSelected())
    {
        const std::pair<size_t, std::string> parts[] = {
            {m_group->objects.size(), _LC("TerrainEditor", "objects")}, {m_group->trees.size(), _LC("TerrainEditor", "trees")},
            {m_group->road_pieces.size(), _LC("TerrainEditor", "pieces of roads or rails")}, {m_group->waters.size(), _LC("TerrainEditor", "rivers or lakes")} };
        std::string name;
        for (auto const& part : parts)
        {
            if (part.first > 0) { name += fmt::format("{}{} {}", name.empty() ? "" : ", ", part.first, part.second); }
        }
        return name;
    }
    return this->HasSelection() ? this->FetchSelectedObject()->name : std::string();
}

Ogre::Vector3 TerrainEditor::GetSelectionPosition()
{
    if (this->IsTreeSelected())
    {
        TerrainPtr terrain = App::GetGameContext()->GetTerrain();
        TObjTreeInstance const& tree = terrain->getObjectManager()->GetPaintedTrees().at(m_selected_tree_id).def;
        return Ogre::Vector3(tree.x, terrain->getHeightAt(tree.x, tree.z), tree.z);
    }
    if (this->IsGroupSelected())
    {
        return m_group_middle;
    }
    return this->HasSelection() ? this->FetchSelectedObject()->getPosition() : Ogre::Vector3::ZERO;
}

Ogre::Vector3 TerrainEditor::GetSelectionRotation()
{
    if (this->IsTreeSelected())
    {
        return Ogre::Vector3(0.f, App::GetGameContext()->GetTerrain()->getObjectManager()->GetPaintedTrees().at(m_selected_tree_id).def.yaw, 0.f);
    }
    return (m_selected_object_id != TERRAINEDITOROBJECTID_INVALID) ? this->FetchSelectedObject()->getRotation() : Ogre::Vector3::ZERO;
}

std::vector<TerrainEditorBox> TerrainEditor::GetSelectionBoxes()
{
    std::vector<TerrainEditorBox> boxes;
    if (this->IsTreeSelected())
    {
        boxes.push_back(TerrainPicker::GetTreeBox(App::GetGameContext()->GetTerrain()->getObjectManager()->GetPaintedTrees().at(m_selected_tree_id)));
    }
    for (TerrainEditorObjectPtr const& object : this->GetSelectedObjects()) { boxes.push_back(TerrainPicker::GetObjectBox(object)); }
    for (TerrainSelection::Tree const& member : m_group->trees) { boxes.push_back(TerrainPicker::GetTreeBox(TerrainObjectManager::PaintedTree{ member.placed, {} })); }
    return boxes;
}

void TerrainEditor::DeleteSelection()
{
    this->CommitTransform();
    if (this->IsTreeSelected())
    {
        m_tree_painter->DeleteTrees({ m_selected_tree_id });
        m_selected_tree_id = -1;
    }
    else if (this->IsGroupSelected())
    {
        const TerrainSelection group = *m_group;
        this->ClearSelectedObject();
        TerrainEditorObjectPtrVec const& list = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();
        m_history->BeginGroup();
        for (TerrainSelection::Object const& member : group.objects)
        {
            const auto found = std::find(list.begin(), list.end(), member.object);
            if (found != list.end()) { m_placer->Delete(static_cast<TerrainEditorObjectID_t>(found - list.begin())); }
        }
        std::vector<int> trees;
        for (TerrainSelection::Tree const& member : group.trees) { trees.push_back(member.id); }
        m_tree_painter->DeleteTrees(trees);
        std::vector<TerrainRoadBuilder::Handle> pieces;
        for (TerrainSelection::RoadPiece const& member : group.road_pieces) { pieces.push_back(member.handle); }
        m_road_builder->DeletePieces(pieces);
        if (!group.waters.empty()) { m_river_builder->DeleteWaters(group.waters); }
        m_history->EndGroup();
    }
    else if (this->HasSelection())
    {
        m_placer->Delete(m_selected_object_id);
    }
}

static Ogre::MaterialPtr GetHighlightMaterial()
{
    static const char* NAME = "TerrainEditorHighlight";
    Ogre::MaterialPtr material = Ogre::MaterialManager::getSingleton().getByName(NAME, Ogre::RGN_INTERNAL);
    if (!material)
    {
        // Adds light to what is already on the screen
        material = Ogre::MaterialManager::getSingleton().create(NAME, Ogre::RGN_INTERNAL);
        material->setReceiveShadows(false);
        Ogre::Pass* pass = material->getTechnique(0)->getPass(0);
        pass->setAmbient(Ogre::ColourValue::Black);
        pass->setDiffuse(Ogre::ColourValue::Black);
        pass->setSelfIllumination(0.45f, 0.33f, 0.02f);
        pass->setSceneBlending(Ogre::SBT_ADD);
        pass->setDepthWriteEnabled(false);
        pass->setDepthBias(4.f, 1.f);
        pass->setFog(/*overrideScene:*/true, Ogre::FOG_NONE);
    }
    return material;
}

static std::string GetHighlightName(int number) { return fmt::format("TerrainEditorHighlight{}", number); }

void TerrainEditor::UpdateHighlight()
{
    // Found by name: they are destroyed along with the objects
    Ogre::SceneManager* scene = App::GetGfxScene()->GetSceneManager();
    for (int i = 0; i < m_num_highlights; i++)
    {
        if (scene->hasEntity(GetHighlightName(i))) { scene->destroyEntity(GetHighlightName(i)); }
    }
    m_num_highlights = 0;
    for (TerrainEditorObjectPtr const& object : this->GetSelectedObjects()) { this->HighlightObject(object); }
}

/// A second entity over the object's own one
void TerrainEditor::HighlightObject(TerrainEditorObjectPtr const& object)
{
    Ogre::SceneManager* scene = App::GetGfxScene()->GetSceneManager();
    Ogre::SceneNode* node = object->static_object_node;
    if (!node)
        return; // A vehicle; the panel draws a box around it

    try
    {
        for (Ogre::MovableObject* movable : node->getAttachedObjects())
        {
            if (movable->getMovableType() != Ogre::MOT_ENTITY)
                continue;

            Ogre::Entity* entity = static_cast<Ogre::Entity*>(movable);
            if (entity->hasSkeleton())
                continue; // The copy would stand still

            Ogre::Entity* highlight = scene->createEntity(GetHighlightName(m_num_highlights), entity->getMesh());
            m_num_highlights++;
            highlight->setMaterial(GetHighlightMaterial());
            highlight->setCastShadows(false);
            node->attachObject(highlight);
            break;
        }
    }
    catch (...)
    {
        RoR::HandleGenericException("Highlighting the selected object");
    }
}

TerrainEditorObjectID_t TerrainEditor::GetSelectedObjectID() const
{ 
    return m_selected_object_id; 
}

const TerrainEditorObjectPtr& TerrainEditor::FetchSelectedObject()
{
    if (m_selected_object_id == TERRAINEDITOROBJECTID_INVALID)
    {
        return TERRAINEDITOROBJECTPTR_NULL;
    }

    auto& object_list = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();
    ROR_ASSERT(m_selected_object_id < (int)object_list.size());
    if (m_selected_object_id >= (int)object_list.size())
    {
        LOG(fmt::format("[RoR|TerrainEditor] INTERNAL ERROR - `m_selected_object_id` '{}' >= `(int)object_list.size()` '{}'",
            m_selected_object_id, (int)object_list.size()));
        return TERRAINEDITOROBJECTPTR_NULL;
    }

    return object_list[m_selected_object_id];
}

// -------------------
// TerrainEditorObject

Ogre::Vector3 const& TerrainEditorObject::getPosition()
{
    return position;
}

Ogre::Vector3 const& TerrainEditorObject::getRotation()
{
    return rotation;
}

void TerrainEditorObjectRefreshActorVisual(TerrainEditorObjectPtr obj)
{
    ROR_ASSERT(obj->actor_instance_id != ACTORINSTANCEID_INVALID);
    const ActorPtr& actor = App::GetGameContext()->GetActorManager()->GetActorById(obj->actor_instance_id);
    ROR_ASSERT(actor != ActorManager::ACTORPTR_NULL);
    if (actor != ActorManager::ACTORPTR_NULL)
    {
        const ActorPlace place = obj->actor_place = App::GetGameContext()->GetTerrain()->getObjectManager()->GetActorPlace(obj);
        ActorModifyRequest* req = new ActorModifyRequest();
        req->amr_type = ActorModifyRequest::Type::SOFT_RESPAWN;
        req->amr_actor = actor->ar_instance_id;
        req->amr_softrespawn_position = place.position;
        req->amr_softrespawn_rotation = place.orientation;
        req->amr_softrespawn_ground = place.ground;
        App::GetGameContext()->PushMessage(Message(MSG_SIM_MODIFY_ACTOR_REQUESTED, (void*)req));
        req = nullptr;
    }
}

void TerrainEditorObject::setPosition(Ogre::Vector3 const& pos)
{
    if (static_geometry_baked)
    {
        App::GetGameContext()->GetTerrain()->getObjectManager()->UnbakeObject(this); // moving: render it on its own again
    }
    position = pos;
    if (static_object_node)
    {
        static_object_node->setPosition(pos);
        moved_in_editor |= App::sim_state->getEnum<SimState>() == SimState::EDITOR_MODE;
    }
    else if (special_object_type != TObjSpecialObject::NONE)
    {
        TerrainEditorObjectRefreshActorVisual(this);
    }
}

void TerrainEditorObject::setRotation(Ogre::Vector3 const& rot)
{
    if (static_geometry_baked)
    {
        App::GetGameContext()->GetTerrain()->getObjectManager()->UnbakeObject(this); // moving: render it on its own again
    }
    rotation = rot;
    if (static_object_node)
    {
        static_object_node->setOrientation(TerrainObjectManager::CalcObjectOrientation(rot, mode_standard));
        moved_in_editor |= App::sim_state->getEnum<SimState>() == SimState::EDITOR_MODE;
    }
    else if (special_object_type != TObjSpecialObject::NONE)
    {
        TerrainEditorObjectRefreshActorVisual(this);
    }
}

std::string const& TerrainEditorObject::getName()
{
    return name;
}

std::string const& TerrainEditorObject::getInstanceName()
{
    return instance_name;
}

std::string const& TerrainEditorObject::getType()
{
    return type;
}

TObjSpecialObject TerrainEditorObject::getSpecialObjectType()
{
    return special_object_type;
}

void TerrainEditorObject::setSpecialObjectType(TObjSpecialObject type)
{
    special_object_type = type;
}

ActorInstanceID_t TerrainEditorObject::getActorInstanceId()
{
    return actor_instance_id;
}

void TerrainEditorObject::setActorInstanceId(ActorInstanceID_t instance_id)
{
    actor_instance_id = instance_id;
}

// ----------------------------------------------------------------------------
// New flat map
// ----------------------------------------------------------------------------

namespace
{

bool WriteBinaryFile(std::string const& path, const void* data, size_t size)
{
    std::ofstream file(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
    if (!file)
    {
        return false;
    }
    file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    return file.good();
}

bool WriteTextFile(std::string const& path, std::string const& text)
{
    return WriteBinaryFile(path, text.data(), text.size());
}

/// For files and folders. It's written into the .otc files as well, so only what can't have a meaning there
std::string MakeFilename(std::string const& name)
{
    std::string result;
    for (const char c : name)
    {
        const unsigned char code = static_cast<unsigned char>(c);
        if ((code & 0xC0) == 0x80)
            continue; // The rest of an UTF-8 character
        const bool is_plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        result += is_plain ? c : '_';
    }
    return result;
}

} // anonymous namespace

bool TerrainEditor::CanDeleteProject(CacheEntryPtr const& entry)
{
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::u8path(entry->resource_bundle_path);
    if (entry->deleted || entry->fext != "terrn2" || entry->resource_bundle_type != "FileSystem"
        || !std::filesystem::equivalent(folder.parent_path(), std::filesystem::u8path(App::sys_projects_dir->getStr()), error))
        return false;

    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    if (terrain && (terrain->getCacheEntry()->resource_bundle_path == entry->resource_bundle_path
            || terrain->GetTerrainEditor()->GetSavedEntry()->resource_bundle_path == entry->resource_bundle_path))
        return false;

    ActorPtrVec& actors = App::GetGameContext()->GetActorManager()->GetActors();
    return std::none_of(actors.begin(), actors.end(), [&entry](ActorPtr& actor)
        { return actor->getUsedActorEntry() && actor->getUsedActorEntry()->resource_bundle_path == entry->resource_bundle_path; });
}

void TerrainEditor::DeleteProject(CacheEntryPtr const& entry)
{
    if (!CanDeleteProject(entry)) // Loaded meanwhile
        return;

    const std::string name = entry->dname;
    const std::string folder = entry->resource_bundle_path;
    App::GetCacheSystem()->ForgetBundle(folder);
    const bool is_deleted = MoveToTrash(folder);
    LOG(fmt::format("[RoR|TerrainEditor] Deleting project '{}': {}", folder, is_deleted ? "done" : "failed"));
    App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, is_deleted ? Console::CONSOLE_SYSTEM_NOTICE : Console::CONSOLE_SYSTEM_ERROR,
        is_deleted ? fmt::format(fmt::runtime(_L("Project '{}' was deleted")), name)
            : fmt::format(fmt::runtime(_L("The folder '{}' could not be deleted completely; is a file of it open in another program?")), folder));
}

std::string TerrainEditor::CreateFlatMap(NewMapRequest const& request)
{
    // A free name
    std::string title = request.name;
    Ogre::StringUtil::trim(title);
    if (title.empty())
    {
        title = "FlatMap";
    }
    const std::string base_title = title;
    const std::string base = MakeFilename(title);
    std::string name = base;
    for (int number = 2; FolderExists(PathCombine(App::sys_projects_dir->getStr(), name)); number++)
    {
        name = fmt::format("{}{}", base, number);
        title = fmt::format("{} {}", base_title, number);
    }

    // The project is created by copying a template folder, like importing a zipped terrain does
    const std::string folder = PathCombine(App::sys_cache_dir->getStr(), "flat_map_template");
    std::error_code ignored;
    std::filesystem::remove_all(std::filesystem::u8path(folder), ignored); // Files of an earlier map must not be copied along
    CreateFolder(folder);
    auto path = [&folder](std::string const& file) { return PathCombine(folder, file); };

    // 2 m between the heights; more on the biggest maps, else they'd have 16 million of them
    const int page_size = std::min(request.size / 2, 2048) + 1;
    const int blend_map_size = std::min(request.size / 2, 2048); // Painting is as fine, too
    const float world_height = 200.f; // Grows on saving if the ground is raised higher
    const float ground = static_cast<float>(Math::Clamp(request.ground_height, 0, NewMapRequest::MAX_HEIGHT));
    const float water = request.has_water ? static_cast<float>(Math::Clamp(request.water_height, 0, NewMapRequest::MAX_HEIGHT)) : ground;
    std::vector<uint16_t> raw(static_cast<size_t>(page_size) * page_size, static_cast<uint16_t>(ground / world_height * 65535.f));

    // Something to stand on in the sea
    float start = ground;
    if (request.has_water && water > ground)
    {
        start = water + 2.f;
        const float flat_radius = 50.f;
        const float shore = std::min(10.f + (start - ground) * 6.f, request.size * 0.5f - flat_radius); // Not too steep to drive, but inside of the map
        const float spacing = static_cast<float>(request.size) / (page_size - 1);
        const int center = page_size / 2;
        const int reach = std::min(static_cast<int>((flat_radius + shore) / spacing) + 1, center);
        for (int y = center - reach; y <= center + reach; y++)
        {
            for (int x = center - reach; x <= center + reach; x++)
            {
                const float distance = Vector2(static_cast<float>(x - center), static_cast<float>(y - center)).length() * spacing;
                const float slope = Math::Clamp((distance - flat_radius) / shore, 0.f, 1.f);
                const float share = 1.f - slope * slope * (3.f - 2.f * slope);
                raw[static_cast<size_t>(y) * page_size + x] = static_cast<uint16_t>((ground + (start - ground) * share) / world_height * 65535.f);
            }
        }
    }

    // OGRE's terrain material holds fewer of them next to 4 shadow maps (16 textures: 9 grounds, 2 with blend maps, 1 normal map), the last
    // ones are left out. All with the same size: OGRE mixes up the sizes from the fifth layer on (TerrainSurface::updateParams()).
    // The physically based ones have two more textures each, see `TerrainPbrMaterial`.
    static const size_t MAX_USUAL_GROUNDS = 9;
    const bool is_pbr = request.is_pbr;
    std::vector<GameGround> grounds;
    for (GameGround const& ground : GetGameGrounds())
    {
        if (ground.is_usual || ground.name == request.ground) { grounds.push_back(ground); }
    }
    const float usual_size = 8.f;
    std::stable_partition(grounds.begin(), grounds.end(), [&request](GameGround const& g) { return request.ground == g.name; }); // The first one is everywhere
    if (!is_pbr && grounds.size() > MAX_USUAL_GROUNDS) { grounds.erase(grounds.begin() + MAX_USUAL_GROUNDS, grounds.end()); }

    bool ok = true;
    try
    {
        ok = ok && WriteBinaryFile(path(name + ".raw"), raw.data(), raw.size() * sizeof(uint16_t));
        App::GetContentManager()->AddResourcePack(ContentManager::ResourcePack::TERRAIN_EDITOR);
        if (!is_pbr) // Too big for a copy in every map, and only this game can show them anyway
        {
            for (GameGround const& ground : grounds) // Copied, so the map stays complete when it is passed on
            {
                const std::string texture = fmt::format("ground_{}.dds", ground.name);
                const Ogre::String data = Ogre::ResourceGroupManager::getSingleton().openResource(
                    texture, ContentManager::ResourcePack::TERRAIN_EDITOR.resource_group_name)->getAsString();
                ok = ok && WriteBinaryFile(path(texture), data.data(), data.size());
            }
        }

        // Empty blend maps for the layers that can be painted
        std::vector<uint8_t> empty(256 * 256, 0);
        Ogre::Image blend;
        blend.loadDynamicImage(empty.data(), 256, 256, 1, Ogre::PF_L8);
        std::string page = fmt::format("{}.raw\n{}\n", name, grounds.size());
        for (size_t i = 0; i < grounds.size(); i++)
        {
            const std::string blend_map = (i > 0) ? fmt::format("flat_blend{}.png", i) : " ";
            if (i > 0)
            {
                blend.save(path(blend_map));
            }
            if (is_pbr)
                page += fmt::format("{0}, pbr_{1}.dds, pbr_{1}_n.dds, {2}, R, 1, pbr_{1}_orm.dds", grounds[i].size, grounds[i].name, blend_map);
            else if (i > 0)
                page += fmt::format("{}, ground_{}.dds, , {}, R, 1", usual_size, grounds[i].name, blend_map);
            else
                page += fmt::format("{}, ground_{}.dds", usual_size, grounds[i].name);
            page += "\n";
        }
        ok = ok && WriteTextFile(path(name + "-page-0-0.otc"), page);

        ok = ok && WriteTextFile(path(name + ".otc"), fmt::format(
            "WorldSizeX={3}\nWorldSizeY={4}\nWorldSizeZ={3}\nPageSize={0}\nPagesX=0\nPagesZ=0\n"
            "PageFileFormat={1}-page-{{X}}-{{Z}}.otc\nHeightmap.0.0.raw.size={0}\nHeightmap.0.0.raw.bpp=2\n"
            "MaxPixelError=5\nminBatchSize=33\nmaxBatchSize=65\nLayerBlendMapSize={5}\nCompositeMapSize=1024\n{2}=1\n"
            "disableCaching=1\n", // The cache goes by name: an earlier, deleted map of this name would show up
            page_size, name, is_pbr ? "PhysicallyBasedLayers" : "SpecularMappingEnabled", request.size, world_height, blend_map_size));

        ok = ok && WriteTextFile(path(name + ".terrn2"), fmt::format(
            "[General]\nName = {0}\nGeometryConfig = {1}.otc\nWater = {2}\nWaterLine = {3:.2f}\nAmbientColor = 1.0, 1.0, 1.0\n"
            "StartPosition = {4:.1f}, {5:.1f}, {4:.1f}\nCategoryID = 129\nVersion = 1\n\n[Objects]\n\n[Scripts]\n",
            title, name, request.has_water ? 1 : 0, water, request.size * 0.5f, start + 1.f));
    }
    catch (...) // Texture not found or image not written
    {
        RoR::HandleGenericException("Creating a flat map");
        ok = false;
    }

    if (!ok)
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_ERROR,
            fmt::format(fmt::runtime(_L("Could not write the files of the new map to '{}'")), folder));
        return "";
    }

    CacheEntryPtr source = new CacheEntry();
    source->fext = "terrn2";
    source->fname = name + ".terrn2";
    source->dname = name;
    source->resource_bundle_type = "FileSystem";
    source->resource_bundle_path = folder;

    CreateProjectRequest project_request;
    project_request.cpr_type = CreateProjectRequestType::DEFAULT;
    project_request.cpr_name = name;
    project_request.cpr_source_entry = source;
    CacheEntryPtr project = App::GetCacheSystem()->CreateProject(&project_request);
    if (!project)
    {
        return ""; // Reported by the cache system
    }

    project->dname = title;
    return App::GetCacheSystem()->GetQualifiedFilename(project);
}

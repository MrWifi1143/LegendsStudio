// A level (Z-A): a Trinity scene turned into placed objects - each with its model, its world matrix and where its
// placement lives in the files, so moving it in the editor writes the game's own bytes:
//   trinity_SceneObject     {0 name, 1 transform {0 scale, 1 rotation (radians), 2 translation}}, with components:
//     trinity_ModelComponent          {0 .trmdl path}
//     trinity_ModelInstancerComponent {0 .trins path}: copies of the model, a column-major 4x4 matrix each
//   trinity_ObjectTemplate  {0 name, 2 .trsot template (a small scene: its objects and models), 5 its SceneObject}
//   SubScene                {0 another .trscn}: a layer of the level
// Objects inside a template follow the template's placement (selecting one selects the template).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../vfs/game.h"
#include "model.h"
#include "scene.h"

namespace ls {

struct LevelFile {
    std::string path;
    Bytes data;
    bool dirty = false;
};

// where an object's placement is stored
// Srt: 3 x 3 floats scale / rotation / translation (Z-A); Matrix: 16 floats; Fields: Arceus's placement tables - nine
// separate float fields (position, rotation in degrees, scale; at[] -1 where the file leaves one at its default)
enum class PlaceKind { None, Srt, Matrix, Fields };

struct LevelObject {
    std::string name, type, model;  // type: "object", "group", "instance", "template", "template part", "npc", "npc part"
    std::string note;               // (shown with it: an Arceus NPC's story stage)
    int story_from = -1, story_to = -1;  // (an Arceus NPC variant: the story values it stands there for)
    uint64_t chara = 0;             // (an Arceus NPC: its character's hash, NpcData::arceus_look)
    int spawn = -1;                 // (an Arceus Pokemon spawner: its index in PokemonData::arceus_area)
    int model_id = -1;              // Level::models
    float local[16], world[16];     // column-major; world = parent's world (or identity) * local
    int parent = -1;                // the object it sits in
    int owner = -1;                 // the object selecting it selects (itself when it can be moved)
    PlaceKind kind = PlaceKind::None;
    int layer = 0;                  // Level::layers: the (sub-)scene it comes from
    int file = -1;                  // Level::files
    int64_t at[9] = {0, 0, 0, -1, -1, -1, -1, -1, -1};  // Srt: offsets of scale, rotation, translation; Matrix: at[0];
                                                       // Fields: position x y z, rotation x y z, scale x y z
};

// a scene or sub-scene of the level (SubScene entries: the room, its gimmicks, alternative "replace" states...)
struct LevelLayer {
    std::string path;
    int parent = -1;
    bool visible = true;
    int objects = 0;
};

struct Level {
    std::string scene_path;
    std::vector<LevelLayer> layers;
    std::vector<LevelFile> files;
    std::vector<LevelObject> objects;
    std::vector<std::string> models;  // distinct .trmdl paths (objects refer by index)
    std::vector<std::string> warnings;
    std::vector<Model> inline_models;  // models made here (Arceus's terrain): models[] entries "@<index>"
    bool load(Game &g, const std::string &scene_path, std::string &err);
    // Arceus: an area ("ha_area00"): its terrain (heightfield, trees) and its placed props (bg_parts)
    bool load_area(Game &g, const std::string &area, std::string &err);
    // an editable object's placement -> its bytes (and the world matrices of everything it moves)
    void set_world(int obj, const float m[16]);
    // an object's placement as it is (its bytes and local matrix), put back exactly by restore (undo)
    struct Placement {
        int obj = -1;
        float local[16];
        bool dirty = false;
        std::vector<std::pair<int64_t, std::vector<uint8_t>>> bytes;
    };
    Placement placement(int obj) const;
    void restore(const Placement &p);
    void update_world(int obj);  // (it and everything inside it, from their local matrices)
    // another scene (and its sub-scenes) as a layer of its own (Z-A: the NPC spawner scenes beside a level)
    bool add_scene(Game &g, const std::string &path, bool visible, std::string &err);
    // a model drawn as part of an object (an NPC's parts): a child that moves with it, selected as it
    int add_part(int obj, const std::string &model);
    void clear_parts(int obj);        // (its parts hidden: before new ones, when its look changes)
    int marker_model();               // a small standing figure for what has no model of its own (an "@" model)
    int marker_ = -1;
};

void mat_identity(float m[16]);
void mat_mul(const float a[16], const float b[16], float out[16]);  // out = a * b
void mat_from_srt(const float s[3], const float r[3], const float t[3], float m[16]);
void mat_to_srt(const float m[16], float s[3], float r[3], float t[3]);
bool mat_invert(const float m[16], float out[16]);

}  // namespace ls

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
#include "scene.h"

namespace ls {

struct LevelFile {
    std::string path;
    Bytes data;
    bool dirty = false;
};

// where an object's placement is stored
enum class PlaceKind { None, Srt, Matrix };  // Srt: 9 floats scale / rotation / translation; Matrix: 16 floats

struct LevelObject {
    std::string name, type, model;  // type: "object", "group", "instance", "template", "template part"
    int model_id = -1;              // Level::models
    float local[16], world[16];     // column-major; world = parent's world (or identity) * local
    int parent = -1;                // the object it sits in
    int owner = -1;                 // the object selecting it selects (itself when it can be moved)
    PlaceKind kind = PlaceKind::None;
    int layer = 0;                  // Level::layers: the (sub-)scene it comes from
    int file = -1;                  // Level::files
    size_t at[3] = {0, 0, 0};       // Srt: byte offsets of scale, rotation, translation; Matrix: at[0]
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
    bool load(Game &g, const std::string &scene_path, std::string &err);
    // an editable object's placement -> its bytes (and the world matrices of everything it moves)
    void set_world(int obj, const float m[16]);
};

void mat_identity(float m[16]);
void mat_mul(const float a[16], const float b[16], float out[16]);  // out = a * b
void mat_from_srt(const float s[3], const float r[3], const float t[3], float m[16]);
void mat_to_srt(const float m[16], float s[3], float r[3], float t[3]);
bool mat_invert(const float m[16], float out[16]);

}  // namespace ls

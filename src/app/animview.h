// The animation editor: a skinned model (.trmdl with its .trskl), its bones drawn over it, the weights a bone has on
// the mesh, and its animations (.tranm beside it) played on a timeline. Edits: a bone's rest pose (scale /
// rotation / translation in the .trskl) and the rotation keys of an animation (re-packed in place); both saved into
// the mod.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../formats/model.h"
#include "../formats/skeleton.h"
#include "texcache.h"

namespace ls {

class AnimView {
public:
    bool open(Game &g, const std::string &model, std::string &err);
    bool is_open() const { return !model_path_.empty(); }
    void windows(Game &g);  // "Animation" (view + timeline), "Bones", "Bone"
    bool save(Game &g, std::string &err);  // the edited skeleton / animation into the mod
    bool dirty() const {
        if (skel_dirty_) return true;
        for (const Anim &a : anims_) if (a.dirty) return true;
        for (const auto &[p, d] : mat_dirty_) if (d) return true;
        return false;
    }
    bool select_bone(const std::string &name);
    std::string status;
    bool want_controls = false;  // ("?" pressed)
    int focus_materials = 0;  // (frames until the Materials panel comes to the front)
    std::string want_export, want_replace;  // (a texture's path: main opens the file dialog for it)
    const std::string &model_path() const { return model_path_; }
    void textures_window();                 // "Materials": each part's material and its textures
    void forget_texture(const std::string &path);
    void apply_material_file(const std::string &file, const Bytes &b);
    size_t names_learnt = 0;               // (open: animation names found for unnamed pack entries)
    std::vector<std::string> hint_names;   // other models' .tranm names (the other game's too): name patterns to try

private:
    void ensure_gl();
    void ensure_target(int w, int h);
    void pose();                 // world / skin matrices for the current frame
    void draw(int w, int h);
    void bone_tree(int b);
    void find_anims(Game &g, const std::string &model);
    int load_anim(Game &g, int i);
    std::string model_path_;
    Model model_;
    Skeleton skel_;
    std::string skel_path_;
    bool skel_dirty_ = false;
    struct Anim {
        int file = -1;                     // Game::files() index
        std::string label;
        std::unique_ptr<Animation> a;      // (loaded on demand)
        bool dirty = false;
    };
    std::vector<Anim> anims_;
    int anim_ = -1;              // -1: rest pose
    float frame_ = 0, speed_ = 1;
    bool playing_ = true;
    std::vector<float> world_, skin_;
    int sel_ = -1;
    bool show_weights_ = true, show_bones_ = true, show_mesh_ = true;
    std::vector<std::vector<int>> kids_;
    // GL
    void note_bytes(const std::string &key, const std::string &label, const Bytes &before,
                    std::function<void(AnimView &, const Bytes &)> apply, std::function<Bytes(AnimView &)> now);
    int gen_ = 0;  // (a new model opened: undo steps of the old one do nothing)
    MatShader shader_;
    Game *game_ = nullptr;
    std::map<std::string, Material> materials_;
    std::vector<DrawMaterial> part_mats_;  // (by model_.parts)
    std::vector<bool> part_hidden_;  // (meshes its idle's .tracm hides)
    std::vector<std::string> rare_mtr_;  // (Z-A Pokemon: its .trmmt's "rare" variation's material files - the shiny colours)
    bool shiny_ = false;
    void set_shiny(Game &g, bool on);
    std::map<std::string, Bytes> mat_files_;  // .trmtr files being edited (colours), by path
    std::map<std::string, bool> mat_dirty_;
    bool textured_ = true, uv_dirty_ = true;
    unsigned vao_ = 0, vbo_ = 0, uv_vbo_ = 0, ibo_ = 0, fbo_ = 0, tex_ = 0, depth_ = 0;
    int tw_ = 0, th_ = 0;
    float yaw_ = 0.6f, pitch_ = 0.2f, dist_ = 2, target_[3] = {0, 0.3f, 0};
    int focus_frames_ = 0;
};

}  // namespace ls

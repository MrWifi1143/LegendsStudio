// Undo / redo (Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z) for the editors: each edit pushes what puts it back and what does it
// again. A drag (the gizmo, a number box, a colour) is one step. Steps belong to an owner, dropped when what they
// change goes away (another level or model opened, another mod).
#pragma once
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace ls {

enum class UndoOwner { Level, Anim, Table, ModFiles, Messages, Talk, Events };

struct UndoStep {
    std::string label;
    UndoOwner owner = UndoOwner::Level;
    std::function<void()> undo, redo;
};

class UndoStack {
public:
    void push(UndoStep s) {
        done_.push_back(std::move(s));
        if (done_.size() > 300) done_.erase(done_.begin());
        undone_.clear();
    }
    bool can_undo() const { return !done_.empty(); }
    bool can_redo() const { return !undone_.empty(); }
    const std::string &undo_label() const { return done_.back().label; }
    const std::string &redo_label() const { return undone_.back().label; }
    // an edit as it happens: steps with the same key while the mouse is held (or a field is active) are one step,
    // made when settle() finds the editing over. undo puts back the state from before the first change; redo is
    // made then, from the state as it is at the end.
    void change(UndoOwner o, const std::string &key, const std::string &label, std::function<void()> undo,
                std::function<std::function<void()>()> make_redo) {
        if (pending_ && pend_key_ != key) commit();
        if (pending_) return;  // (the same edit going on: its first state is kept)
        pending_ = true, pend_key_ = key;
        pend_ = UndoStep{label, o, std::move(undo), nullptr};
        pend_redo_ = std::move(make_redo);
    }
    void settle(bool idle) { if (pending_ && idle) commit(); }
    std::string undo() {
        commit();
        if (done_.empty()) return "";
        UndoStep s = std::move(done_.back());
        done_.pop_back();
        if (s.undo) s.undo();
        undone_.push_back(std::move(s));
        return undone_.back().label;
    }
    std::string redo() {
        commit();
        if (undone_.empty()) return "";
        UndoStep s = std::move(undone_.back());
        undone_.pop_back();
        if (s.redo) s.redo();
        done_.push_back(std::move(s));
        return done_.back().label;
    }
    void drop(UndoOwner o) {
        if (pending_ && pend_.owner == o) pending_ = false;
        auto gone = [o](const UndoStep &s) { return s.owner == o; };
        done_.erase(std::remove_if(done_.begin(), done_.end(), gone), done_.end());
        undone_.erase(std::remove_if(undone_.begin(), undone_.end(), gone), undone_.end());
    }
    void trim(UndoOwner o, size_t keep) {  // (the oldest steps of an owner beyond keep: big ones, like whole files)
        size_t n = 0;
        for (auto it = done_.rbegin(); it != done_.rend(); ++it) n += it->owner == o;
        while (n > keep) {
            auto it = std::find_if(done_.begin(), done_.end(), [o](const UndoStep &s) { return s.owner == o; });
            if (it == done_.end()) break;
            done_.erase(it), n--;
        }
    }
    void clear() { done_.clear(), undone_.clear(), pending_ = false; }

private:
    void commit() {
        if (!pending_) return;
        pending_ = false;
        pend_.redo = pend_redo_ ? pend_redo_() : nullptr;
        push(std::move(pend_));
    }
    std::vector<UndoStep> done_, undone_;
    bool pending_ = false;
    std::string pend_key_;
    UndoStep pend_;
    std::function<std::function<void()>()> pend_redo_;
};

inline UndoStack &undo_stack() {
    static UndoStack s;
    return s;
}

}  // namespace ls

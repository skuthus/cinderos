#pragma once

#include <MappedInputManager.h>

#include <cstdint>
#ifdef KINDLE_PW1_NATIVE
#include <mutex>
#endif
#include <utility>
#include <vector>

// Touch support for the Kindle Paperwhite build of the CinderOS (Kindle Keyboard 3) interface.
//
// The K3 screens are driven by keys. On the Paperwhite (KINDLE_PW1_NATIVE) these helpers let
// those same screens work by touch without changing their key logic:
//   - claimKeyEmulation(): called from a key-only screen's loop(); while claimed, the PW1 input
//     driver turns swipes into the keys the screen already handles (left-edge swipe = Back,
//     horizontal swipe = Left/Right, vertical swipe = Up/Down).
//   - HitList: screens record where tabs/rows are drawn, so a tap can select what is under it.
//     Builder collects frame rects locally on the render thread and atomically swaps them in.
//   - injectButton(): a tap that should act like a key press (usually Confirm) on the next frame.
// On Kindle Keyboard 3 / DX (no touch) everything here is an empty inline, so the compiled K3
// behaviour is unchanged.
namespace kindle3::touch {

#ifdef KINDLE_PW1_NATIVE
void claimKeyEmulation();
void injectButton(uint8_t gpioButton);

inline bool tapped(const MappedInputManager& in, int& x, int& y) { return in.wasScreenTapped(x, y); }

class HitList {
 public:
  struct Rect {
    int id, x, y, w, h;
  };

  class Builder {
   public:
    explicit Builder(HitList& target) : target_(target) {}
    ~Builder() { commit(); }

    Builder(const Builder&) = delete;
    Builder& operator=(const Builder&) = delete;

    void add(int id, int x, int y, int w, int h) { rects_.push_back({id, x, y, w, h}); }

    void commit() {
      if (committed_) return;
      committed_ = true;
      target_.replace(std::move(rects_));
    }

   private:
    HitList& target_;
    std::vector<Rect> rects_;
    bool committed_ = false;
  };

  void clear() {
    std::lock_guard<std::mutex> lock(mu_);
    rects_.clear();
  }
  void add(int id, int x, int y, int w, int h) {
    std::lock_guard<std::mutex> lock(mu_);
    rects_.push_back({id, x, y, w, h});
  }
  void replace(std::vector<Rect>&& rects) {
    std::lock_guard<std::mutex> lock(mu_);
    rects_.swap(rects);
  }
  // Id of the rect under (x, y), or -1.
  int at(int x, int y) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& r : rects_) {
      if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return r.id;
    }
    return -1;
  }

 private:
  mutable std::mutex mu_;
  std::vector<Rect> rects_;
};
#else
inline void claimKeyEmulation() {}
inline void injectButton(uint8_t) {}
inline bool tapped(const MappedInputManager&, int&, int&) { return false; }

class HitList {
 public:
  struct Rect {
    int id, x, y, w, h;
  };

  class Builder {
   public:
    explicit Builder(HitList&) {}
    void add(int, int, int, int, int) {}
    void commit() {}
  };

  void clear() {}
  void add(int, int, int, int, int) {}
  void replace(std::vector<Rect>&&) {}
  int at(int, int) const { return -1; }
};
#endif

}  // namespace kindle3::touch

#include "ui/overlay_player.hpp"

#include <algorithm>

namespace overlay {

Player::Player() {
    decoder_.keep_retired(true);
    worker_ = std::thread([this] { run(); });
}
Player::~Player() {
    {
        std::lock_guard<std::mutex> l(m_);
        quit_ = true;
    }
    wake_.notify_all();
    worker_.join();
}
void Player::push(std::vector<uint8_t> sample) {
    {
        std::lock_guard<std::mutex> l(m_);
        // Far behind (a stalled worker): the oldest go - a sync sample comes again within 2 s.
        if (queue_.size() >= 256) queue_.pop_front();
        queue_.push_back(std::move(sample));
    }
    wake_.notify_one();
}
void Player::reset() {
    {
        std::lock_guard<std::mutex> l(m_);
        queue_.clear();
        reset_ = true;
    }
    wake_.notify_one();
}
void Player::run() {
    std::unique_lock<std::mutex> l(m_);
    for (;;) {
        wake_.wait(l, [&] { return quit_ || reset_ || !queue_.empty(); });
        if (quit_) return;
        const bool reset = reset_;
        reset_ = false;
        std::vector<uint8_t> s;
        if (!reset) { s = std::move(queue_.front()); queue_.pop_front(); }
        busy_ = true;
        l.unlock();
        std::string error;
        {
            std::lock_guard<std::mutex> a(apply_);
            if (reset) decoder_.reset();
            else if (!decoder_.apply(s.data(), s.size())) error = decoder_.error();
        }
        l.lock();
        busy_ = false;
        if (!error.empty() && error_.empty()) error_ = error;
        if (queue_.empty() && !reset_) idle_.notify_all();
    }
}
bool Player::snapshot(std::vector<Shown>& out) {
    std::unique_lock<std::mutex> a(apply_, std::try_to_lock);
    if (!a.owns_lock()) return false;
    // Buffers retired before the last snapshot: nothing drawn now points into them.
    std::vector<std::vector<uint32_t>> free_now = std::move(freeing_);
    freeing_ = decoder_.take_retired();
    out.clear();
    const auto& layers = decoder_.layers();
    for (int id = 0; id < 256; ++id) {
        const Layer& l = layers[id];
        if (!l.defined || !l.visible || l.opa <= 2 || l.pixels.empty()) continue;
        Shown s;
        s.id = id; s.z = l.z; s.opa = l.opa; s.r = l.r; s.g = l.g; s.b = l.b;
        s.x = l.x; s.y = l.y; s.w = l.w; s.h = l.h; s.dx = l.dx; s.dy = l.dy;
        s.pixels = l.pixels.data(); s.version = l.version;
        s.dx0 = l.dx0; s.dy0 = l.dy0; s.dx1 = l.dx1; s.dy1 = l.dy1;
        out.push_back(s);
    }
    decoder_.clear_damage();
    a.unlock();
    std::stable_sort(out.begin(), out.end(), [](const Shown& p, const Shown& q) { return p.z < q.z; });
    return true;   // free_now goes here, outside the lock
}
void Player::drain() {
    std::unique_lock<std::mutex> l(m_);
    idle_.wait(l, [&] { return queue_.empty() && !reset_ && !busy_; });
}
std::string Player::error() const {
    std::lock_guard<std::mutex> l(m_);
    return error_;
}

}  // namespace overlay

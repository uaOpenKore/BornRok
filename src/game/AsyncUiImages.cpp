#include "game/AsyncUiImages.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

#include "core/FrameProf.hpp"
#include "formats/ImageIO.hpp"
#include "resource/Vfs.hpp"
#include "upscale/Upscaler.hpp"  // sourceId: the lazy x2's expiry

namespace uaro::uiimg {
namespace {

class Loader {
public:
    ~Loader() {
        {
            std::lock_guard<std::mutex> l(m_);
            stop_ = true;
            jobs_.clear();
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    Ticket push(const Vfs& vfs, std::vector<std::string> paths, bool magenta, bool volume) {
        Ticket t;
        {
            std::lock_guard<std::mutex> l(m_);
            t = ++next_;
            jobs_.push_back({t, &vfs, std::move(paths), magenta, volume});
            if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
        }
        cv_.notify_one();
        return t;
    }
    bool take(Ticket t, std::optional<Image>& out, std::string& path) {
        std::lock_guard<std::mutex> l(m_);
        auto it = done_.find(t);
        if (it == done_.end()) return false;
        out = std::move(it->second.first);
        path = std::move(it->second.second);
        done_.erase(it);
        return true;
    }
    void forget(Ticket t) {
        std::lock_guard<std::mutex> l(m_);
        done_.erase(t);
        std::erase_if(jobs_, [t](const Job& j) { return j.t == t; });
        forgotten_.push_back(t);  // the one decoding now: dropped when it is done
        if (forgotten_.size() > 64) forgotten_.pop_front();
    }
    void cancelAll() {
        std::unique_lock<std::mutex> l(m_);
        jobs_.clear();
        idle_.wait(l, [this] { return running_ == 0; });
        done_.clear();
        forgotten_.clear();
    }

private:
    struct Job {
        Ticket t = 0;
        const Vfs* vfs = nullptr;
        std::vector<std::string> paths;
        bool magenta = false;
        bool volume = false;
    };
    void run() {
        prof::g_background = true;  // not a frame's work
        for (;;) {
            Job j;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [this] { return stop_ || !jobs_.empty(); });
                if (stop_) return;
                j = std::move(jobs_.front());
                jobs_.pop_front();
                ++running_;
            }
            std::optional<Image> img;
            std::string used;
            for (const std::string& p : j.paths) {
                auto bytes = j.vfs->readPreferPng(p);  // HD .webp / .png over the .bmp / .tga
                if (!bytes) continue;
                if (auto dec = decodeImage(*bytes); dec && dec->valid()) {  // PNG/WebP/BMP/TGA by magic
                    if (j.magenta) keyAndDespillMagenta(*dec);
                    if (j.volume) pictureVolume(*dec);
                    img = std::move(dec);
                    used = p;
                    break;
                }
            }
            {
                std::lock_guard<std::mutex> l(m_);
                if (std::find(forgotten_.begin(), forgotten_.end(), j.t) == forgotten_.end())
                    done_[j.t] = {std::move(img), std::move(used)};
                --running_;
            }
            idle_.notify_all();
        }
    }
    std::mutex m_;
    std::condition_variable cv_, idle_;
    std::deque<Job> jobs_;
    std::unordered_map<Ticket, std::pair<std::optional<Image>, std::string>> done_;  // + the path it came from
    std::deque<Ticket> forgotten_;
    std::thread thread_;
    Ticket next_ = 0;
    int running_ = 0;
    bool stop_ = false;
};

Loader& loader() {
    static Loader l;
    return l;
}

}  // namespace

Ticket request(const Vfs& vfs, std::vector<std::string> paths, bool magenta, bool volume) {
    return loader().push(vfs, std::move(paths), magenta, volume);
}

bool take(Ticket t, ui::UiImage& out) {
    std::optional<Image> img;
    std::string path;
    if (!loader().take(t, img, path)) return false;
    if (img) {
        out.w = static_cast<int>(img->width);
        out.h = static_cast<int>(img->height);
        out.tex.createUp(static_cast<u16>(img->width), static_cast<u16>(img->height), std::move(img->rgba),
                         /*smooth=*/true, upscale::sourceId("ui:" + path),  // bilinear icons, not pixelated
                         upscale::kPrioIcon);  // after the NPCs, before the location's textures (S. 21.12)
    }
    return true;
}

void forget(Ticket t) { loader().forget(t); }

void cancelAll() { loader().cancelAll(); }

}  // namespace uaro::uiimg

#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <ragekit/ragekit.h>

namespace fs = std::filesystem;

struct StopError : std::runtime_error {
    StopError() : std::runtime_error("Stopped by user") {}
};

struct OptimizeConfig {
    unsigned threshold = 128;
    unsigned passes = 1; // 1=50%, 2=25%, 3=12.5%
    int lang = 0;        // 0=En, 1=Ru, 2=Uk, 3=De
    bool fast_mip = false;
    bool mip_trim_only = false;
    bool opt_ytd = true;
    bool opt_ydr_tex = true;
    bool replace_lod = false;
    bool clean_hi_ytd = false;
    bool clean_hi_ydr = false;
    bool clean_hi_yft = false;
    bool skip_hi_ytd = true;
    bool in_place = false;
    bool dry_run = false;
    std::vector<std::string> skip_patterns;
};

struct BloatItem {
    std::string type, size_str, details, full_path, disk_path;
    uint64_t bytes = 0;
};

class OptimizerEngine {
public:
    using LogCb = std::function<void(const std::string&)>;
    using ProgressCb = std::function<void(size_t done, size_t total)>;

    OptimizerEngine(LogCb log, ProgressCb prog) : log_(std::move(log)), prog_(std::move(prog)) {}
    void RequestStop() { stop_.store(true, std::memory_order_relaxed); }
    bool IsStopped() const { return stop_.load(std::memory_order_relaxed); }

    int RunUnified(const std::vector<fs::path>& inputs, const fs::path& out_dir, const OptimizeConfig& cfg);
    std::vector<BloatItem> AnalyzeBloat(const std::vector<fs::path>& inputs, const std::vector<std::string>& skips, int lang = 0);
    void InspectYtd(const fs::path& file, int lang = 0);
    void ExportYtd(const fs::path& file, const fs::path& out_dir, int lang = 0);
    void ListRpf(const fs::path& file, int lang = 0);
    void ExtractAllRpf(const fs::path& file, const fs::path& out_dir, int lang = 0);

private:
    LogCb log_;
    ProgressCb prog_;
    std::atomic<bool> stop_{false};

    void CheckStop() const { if (IsStopped()) throw StopError(); }
    void Log(const std::string& s) const { if (log_) log_(s); }

    static const char* T(int lang, const char* en, const char* ru, const char* uk, const char* de) {
        switch (lang) { case 1: return ru; case 2: return uk; case 3: return de; default: return en; }
    }

    static unsigned Workers(size_t count) {
        if (count <= 1) return 1;
        unsigned hw = std::thread::hardware_concurrency();
        return static_cast<unsigned>(std::min<size_t>(std::clamp(hw ? hw : 4u, 1u, 16u), count));
    }

    static std::string ToLower(std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    static std::string NormSlashes(std::string s) {
        for (char& c : s) if (c == '\\') c = '/';
        return s;
    }

    static std::string FormatMiB(uint64_t b) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.2f MiB", static_cast<double>(b) / (1024.0 * 1024.0));
        return buf;
    }

    static std::string FormatDuration(long long ms) {
        double sec = static_cast<double>(ms) / 1000.0;
        char buf[64];
        if (sec >= 3600.0) {
            int hrs = static_cast<int>(sec) / 3600;
            int mins = (static_cast<int>(sec) % 3600) / 60;
            double rem = sec - hrs * 3600.0 - mins * 60.0;
            std::snprintf(buf, sizeof(buf), "%dh %dm %.1fs", hrs, mins, rem);
        } else if (sec >= 60.0) {
            int mins = static_cast<int>(sec) / 60;
            double rem = sec - mins * 60.0;
            std::snprintf(buf, sizeof(buf), "%dm %.1fs", mins, rem);
        } else {
            std::snprintf(buf, sizeof(buf), "%.2fs", sec);
        }
        return buf;
    }

    static bool EndsWith(const std::string& s, std::string_view suf) {
        return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
    }

    static bool IsPlusHiYtd(const std::string& n) {
        auto l = ToLower(n);
        return EndsWith(l, "+hi.ytd") || EndsWith(l, "+hidr.ytd") || EndsWith(l, "+hifr.ytd");
    }
    static bool IsHiYdr(const std::string& n) { return EndsWith(ToLower(n), "_hi.ydr"); }
    static bool IsHiYft(const std::string& n) { return EndsWith(ToLower(n), "_hi.yft"); }

    static bool IsSafeName(const std::string& n) {
        if (n.empty() || n == "." || n == ".." || n.back() == '.' || n.back() == ' ') return false;
        constexpr std::string_view bad = "<>:\"/\\|?*";
        for (unsigned char c : n) if (c < 32 || bad.find(static_cast<char>(c)) != std::string_view::npos) return false;
        return true;
    }

    static std::string SanitizeName(std::string n, size_t idx) {
        constexpr std::string_view bad = "<>:\"/\\|?*";
        for (char& c : n) if (static_cast<unsigned char>(c) < 32 || bad.find(c) != std::string_view::npos) c = '_';
        while (!n.empty() && (n.back() == '.' || n.back() == ' ')) n.pop_back();
        if (n.empty() || n == "." || n == "..") n = "tex_" + std::to_string(idx);
        return n;
    }

    static bool WildcardMatch(std::string_view text, std::string_view pat) {
        size_t t = 0, p = 0, star = std::string_view::npos, match = 0;
        while (t < text.size()) {
            if (p < pat.size() && (pat[p] == '?' || pat[p] == text[t])) { ++t; ++p; }
            else if (p < pat.size() && pat[p] == '*') { star = p++; match = t; }
            else if (star != std::string_view::npos) { p = star + 1; t = ++match; }
            else return false;
        }
        while (p < pat.size() && pat[p] == '*') ++p;
        return p == pat.size();
    }

    static bool IsSkipped(const std::string& raw, const std::vector<std::string>& pats) {
        if (pats.empty() || raw.empty()) return false;
        std::string norm = NormSlashes(ToLower(raw));
        auto slash = norm.find_last_of('/');
        std::string base = (slash == std::string::npos) ? norm : norm.substr(slash + 1);
        for (const auto& raw_p : pats) {
            std::string p = NormSlashes(raw_p);
            if (!p.empty() && (WildcardMatch(norm, p) || WildcardMatch(base, p) || norm.find(p) != std::string::npos))
                return true;
        }
        return false;
    }

    static bool SafeAtomicRename(const fs::path& tmp, const fs::path& dst) {
        for (int i = 0; i < 6; ++i) {
            std::error_code ec;
            fs::rename(tmp, dst, ec);
            if (!ec) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    }

    static bool IsSameOrInside(const fs::path& cand, const fs::path& par) {
        auto c = ToLower(fs::absolute(cand).lexically_normal().generic_string());
        auto p = ToLower(fs::absolute(par).lexically_normal().generic_string());
        if (c == p) return true;
        if (!p.empty() && p.back() != '/') p.push_back('/');
        return c.rfind(p, 0) == 0;
    }

    static fs::path UniqueOutPath(const fs::path& desired, std::set<std::string>& reserved, bool in_place) {
        fs::path cand = desired;
        unsigned idx = 2;
        for (;;) {
            std::error_code ec;
            bool exists = !in_place && fs::exists(cand, ec);
            std::string key = ToLower(fs::absolute(cand).lexically_normal().generic_string());
            if (!exists && reserved.insert(key).second) return cand;
            cand = desired.parent_path() / (desired.stem().string() + "_" + std::to_string(idx++) + desired.extension().string());
        }
    }

    static rk::Rpf OpenTempRpfForVerify(const fs::path& tmp, const std::string& final_name, rk::RpfEncryption enc) {
        if (enc != rk::RpfEncryption::Ng) return rk::Rpf::open(tmp.string());
        rk::Bytes vb = rk::rsc::read_file(tmp.string());
        return rk::Rpf::open_memory(std::move(vb), final_name);
    }

    static bool TryMipBytes(const std::string& fmt, uint32_t w, uint32_t h, size_t& out) {
        if (!w || !h) return false;
        size_t blk = 0;
        if (fmt == "dxt1" || fmt == "bc1" || fmt == "ati1" || fmt == "bc4") blk = 8;
        else if (fmt == "dxt3" || fmt == "bc2" || fmt == "dxt5" || fmt == "bc3" || fmt == "ati2" || fmt == "bc5" || fmt == "bc7") blk = 16;
        if (blk) { out = ((w + 3u) / 4u) * ((h + 3u) / 4u) * blk; return true; }
        size_t bpp = (fmt == "a8" || fmt == "l8") ? 1 :
                     ((fmt == "l16" || fmt == "a1r5g5b5" || fmt == "r5g6b5" || fmt == "a4r4g4b4") ? 2 :
                     ((fmt == "a8r8g8b8" || fmt == "a8b8g8r8" || fmt == "x8r8g8b8" || fmt == "x8b8g8r8" || fmt == "r8g8b8a8") ? 4 : 0));
        if (bpp) { out = static_cast<size_t>(w) * h * bpp; return true; }
        return false;
    }

    static bool TryFastMipSlice(const rk::Texture& orig, unsigned passes, rk::Texture& out) {
        if (!passes || orig.levels <= passes || orig.data.empty()) return false;
        std::string fmt = ToLower(rk::texture_format_name(orig.format));
        uint32_t w = orig.width, h = orig.height, nw = w, nh = h;
        size_t total = 0, drop = 0;
        for (unsigned l = 0; l < orig.levels; ++l) {
            size_t b = 0;
            if (!TryMipBytes(fmt, w, h, b)) return false;
            if (l < passes) drop += b;
            if (l == passes) { nw = w; nh = h; }
            total += b;
            w = std::max(1u, w / 2u); h = std::max(1u, h / 2u);
        }
        if (total != orig.data.size() || !drop || drop >= orig.data.size() || nw < 4 || nh < 4) return false;
        out = orig;
        out.width = static_cast<uint16_t>(nw);
        out.height = static_cast<uint16_t>(nh);
        out.levels = static_cast<uint8_t>(orig.levels - passes);
        out.data.assign(orig.data.begin() + static_cast<ptrdiff_t>(drop), orig.data.end());
        if (orig.gen9) {
            uint32_t mf = out.levels > 1 ? 16u : 6u;
            out.usage_data = (out.usage_data & ~(0x1Fu << 19)) | (mf << 19);
        } else {
            uint64_t rnd = (static_cast<uint64_t>(out.data.size()) + 4095u) & ~uint64_t(4095u);
            out.usage_data = (out.usage_data & ~0x07FFFF80u) | (static_cast<uint32_t>(rnd) & 0x07FFFF80u);
        }
        return true;
    }

    static bool IsNormalMap(const rk::Texture& t) {
        if (t.format == rk::TextureFormat::A8 || t.format == rk::TextureFormat::L8 ||
            t.format == rk::TextureFormat::L16 || t.format == rk::TextureFormat::ATI1 ||
            t.format == rk::TextureFormat::Unknown) return false;
        if (t.usage() == rk::TextureUsage::Normal) return true;
        auto n = ToLower(t.name);
        for (auto s : {"_n", "_nm", "_nrm", "_norm", "_normal", "_bump", "-n", "-nm", "-norm"}) {
            if (EndsWith(n, s) || n.find(std::string(s) + ".") != std::string::npos) return true;
        }
        return false;
    }

    static rk::Image DownsampleNormal(const rk::Image& img) {
        rk::Image out;
        out.width = std::max(1u, img.width / 2); out.height = std::max(1u, img.height / 2);
        out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
        for (uint32_t y = 0; y < out.height; ++y) {
            for (uint32_t x = 0; x < out.width; ++x) {
                uint32_t sx = std::min(x * 2, img.width - 1), sy = std::min(y * 2, img.height - 1);
                uint32_t sx1 = std::min(sx + 1, img.width - 1), sy1 = std::min(sy + 1, img.height - 1);
                uint32_t px[4] = {sx, sx1, sx, sx1}, py[4] = {sy, sy, sy1, sy1};
                double nx = 0, ny = 0, nz = 0; unsigned a = 0;
                for (int s = 0; s < 4; ++s) {
                    const uint8_t* p = img.px(px[s], py[s]);
                    double vx = p[0] / 127.5 - 1.0, vy = p[1] / 127.5 - 1.0, vz = p[2] / 127.5 - 1.0;
                    double l = std::sqrt(vx * vx + vy * vy + vz * vz);
                    if (l > 1e-8) { vx /= l; vy /= l; vz /= l; } else { vx = 0; vy = 0; vz = 1; }
                    nx += vx; ny += vy; nz += vz; a += p[3];
                }
                double al = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (al > 1e-8) { nx /= al; ny /= al; nz /= al; } else { nx = 0; ny = 0; nz = 1; }
                uint8_t* d = out.px(x, y);
                d[0] = static_cast<uint8_t>(std::clamp(std::lround((nx * 0.5 + 0.5) * 255.0), 0l, 255l));
                d[1] = static_cast<uint8_t>(std::clamp(std::lround((ny * 0.5 + 0.5) * 255.0), 0l, 255l));
                d[2] = static_cast<uint8_t>(std::clamp(std::lround((nz * 0.5 + 0.5) * 255.0), 0l, 255l));
                d[3] = static_cast<uint8_t>((a + 2u) / 4u);
            }
        }
        return out;
    }

    static rk::Texture EncodeNormalMips(const rk::Image& base, rk::TextureFormat fmt, const std::string& name, uint32_t req) {
        uint32_t max_l = 1;
        for (uint32_t w = base.width, h = base.height; w > 1 || h > 1; w = std::max(1u, w / 2), h = std::max(1u, h / 2)) ++max_l;
        uint32_t lvls = req == 0 ? max_l : std::min(req, max_l);
        rk::Image cur = base;
        rk::Texture res = rk::encode_texture(cur, fmt, name, 1);
        for (uint32_t l = 1; l < lvls; ++l) {
            cur = DownsampleNormal(cur);
            rk::Texture lvl = rk::encode_texture(cur, fmt, name, 1);
            res.data.insert(res.data.end(), lvl.data.begin(), lvl.data.end());
        }
        res.levels = static_cast<uint8_t>(lvls);
        return res;
    }

    bool OptimizeDict(rk::TextureDictionary& dict, const OptimizeConfig& cfg, uint64_t& saved_bytes,
                      unsigned& resized_cnt, unsigned& fast_cnt, unsigned& skipped_tex) const {
        if (dict.textures.empty()) return false;
        struct Out { uint64_t saved = 0; bool resized = false, fast = false, skipped = false; };
        std::vector<Out> outs(dict.textures.size());
        std::atomic<size_t> next{0};
        std::atomic<bool> stop_hit{false};

        auto work = [&](size_t i) {
            auto& tex = dict.textures[i];
            if (IsSkipped(tex.name, cfg.skip_patterns)) { outs[i].skipped = true; return; }
            if (tex.width <= cfg.threshold && tex.height <= cfg.threshold) { outs[i].skipped = true; return; }
            if (tex.usage() == rk::TextureUsage::DoNotOptimize || tex.usage() == rk::TextureUsage::SkipProcessing) { outs[i].skipped = true; return; }
            if (tex.depth != 1 || (tex.gen9 && tex.gen9->dimension != 1) || tex.format == rk::TextureFormat::Unknown) { outs[i].skipped = true; return; }

            uint64_t old_sz = tex.data.size();
            unsigned passes = 0;
            for (uint32_t pw = tex.width, ph = tex.height, p = 0; p < cfg.passes; ++p) {
                if (p > 0 && pw <= cfg.threshold && ph <= cfg.threshold) break;
                if (pw / 2u < 4u || ph / 2u < 4u) break;
                pw /= 2u; ph /= 2u; ++passes;
            }
            if (!passes) { outs[i].skipped = true; return; }

            try {
                rk::Texture out;
                bool used_fast = false;
                if (cfg.fast_mip && TryFastMipSlice(tex, passes, out)) used_fast = true;
                else if (cfg.mip_trim_only) { outs[i].skipped = true; return; }
                else {
                    bool norm = IsNormalMap(tex);
                    rk::Image img = rk::decode_texture(tex, 0);
                    for (unsigned p = 0; p < passes; ++p) img = norm ? DownsampleNormal(img) : rk::downsample(img);
                    out = norm ? EncodeNormalMips(img, tex.format, tex.name, tex.levels)
                               : rk::encode_texture(img, tex.format, tex.name, tex.levels);
                    out.depth = tex.depth; out.usage_data = tex.usage_data;
                    out.extra_flags = tex.extra_flags; out.unk32 = tex.unk32; out.gen9 = tex.gen9;
                    if (tex.gen9) {
                        uint32_t mf = out.levels > 1 ? 16u : 6u;
                        out.usage_data = (out.usage_data & ~(0x1Fu << 19)) | (mf << 19);
                    } else {
                        uint64_t rnd = (static_cast<uint64_t>(out.data.size()) + 4095u) & ~uint64_t(4095u);
                        out.usage_data = (out.usage_data & ~0x07FFFF80u) | (static_cast<uint32_t>(rnd) & 0x07FFFF80u);
                    }
                }
                if (out.data.size() < old_sz) {
                    outs[i] = {old_sz - out.data.size(), true, used_fast, false};
                    tex = std::move(out);
                } else {
                    outs[i].skipped = true;
                }
            } catch (const StopError&) { throw; }
            catch (...) {}
        };

        unsigned nw = Workers(dict.textures.size());
        if (nw <= 1u) {
            for (size_t i = 0; i < dict.textures.size(); ++i) { CheckStop(); work(i); }
        } else {
            auto loop = [&]() {
                while (!stop_hit.load(std::memory_order_relaxed)) {
                    if (IsStopped()) { stop_hit = true; break; }
                    size_t i = next.fetch_add(1, std::memory_order_relaxed);
                    if (i >= dict.textures.size()) break;
                    try { work(i); } catch (const StopError&) { stop_hit = true; break; }
                }
            };
            std::vector<std::thread> pool;
            for (unsigned w = 1; w < nw; ++w) pool.emplace_back(loop);
            loop();
            for (auto& t : pool) t.join();
            if (stop_hit || IsStopped()) throw StopError();
        }

        bool any = false;
        for (const auto& o : outs) {
            if (o.resized) { saved_bytes += o.saved; ++resized_cnt; if (o.fast) ++fast_cnt; any = true; }
            else if (o.skipped) ++skipped_tex;
        }
        return any;
    }

    static rk::Rpf OpenChildSafe(const rk::Rpf& parent, int idx) {
        try { return parent.open_child(idx); }
        catch (const std::exception&) {
            const auto& e = parent.entries().at(static_cast<size_t>(idx));
            rk::Bytes b = (e.compressed() || e.encrypted) ? parent.extract(idx) : parent.extract_raw(idx);
            if (b.size() >= 16) {
                uint32_t m = 0, enc = 0;
                std::memcpy(&m, b.data(), 4); std::memcpy(&enc, b.data() + 12, 4);
                if (m == 0x52504637u && enc == 0x0FFFFFF9u) {
                    uint32_t open_m = 0x4E45504Fu;
                    std::memcpy(b.data() + 12, &open_m, 4);
                    return rk::Rpf::open_memory(std::move(b), e.name);
                }
            }
            throw;
        }
    }

    static rk::RpfBuilder* ResolveNested(rk::RpfBuilder& root, std::string& rem) {
        rk::RpfBuilder* cur = &root;
        for (;;) {
            auto pos = ToLower(rem).find(".rpf/");
            if (pos == std::string::npos) break;
            std::string np = rem.substr(0, pos + 4);
            cur = cur->nested(np);
            if (!cur) throw rk::Error("Nested archive missing: " + np);
            rem = rem.substr(pos + 5);
        }
        return cur;
    }

    static bool HasPrefixBelow(const std::string& arc_path, const std::set<std::string>& targets) {
        std::string p = ToLower(arc_path + "/");
        auto it = targets.lower_bound(p);
        return it != targets.end() && it->compare(0, p.size(), p) == 0;
    }

    rk::RpfBuilder BuildCleanRpf(const rk::Rpf& arc, const std::string& pref, const std::set<std::string>& hi_rm,
                                 const std::set<std::string>& patches, unsigned depth = 0) const {
        rk::RpfBuilder b;
        const auto& ents = arc.entries();
        for (size_t i = 1; i < ents.size(); ++i) {
            const auto& e = ents[i];
            if (e.is_directory()) { b.add_directory(e.path); continue; }
            std::string full = pref + e.path;
            if (e.is_archive()) {
                if (HasPrefixBelow(full, hi_rm) || HasPrefixBelow(full, patches))
                    b.add_archive(e.path, BuildCleanRpf(OpenChildSafe(arc, static_cast<int>(i)), full + "/", hi_rm, patches, depth + 1));
                else b.add_stored(e.path, arc, static_cast<int>(i));
                continue;
            }
            if (e.is_resource() && hi_rm.count(ToLower(full))) continue;
            b.add_stored(e.path, arc, static_cast<int>(i));
        }
        return b;
    }

    struct RpfPatch { std::string path; rk::Bytes data; bool is_ytd; size_t tex_cnt; };

    void ProcessRpfLevel(const rk::Rpf& arc, const std::string& pref, const OptimizeConfig& cfg,
                         std::vector<RpfPatch>& patches, std::set<std::string>& patch_paths,
                         std::set<std::string>& hi_rm, uint64_t& total_saved, unsigned& total_tex,
                         unsigned& total_fast, unsigned& total_tex_skip, unsigned& total_lods,
                         unsigned& hi_ytd, unsigned& hi_ydr, unsigned& hi_yft, unsigned& errs,
                         size_t& est_done, size_t& est_total, bool single_target, unsigned depth = 0) const {
        if (depth > 32) return;
        const auto& ents = arc.entries();
        est_total += ents.size();
        for (size_t i = 0; i < ents.size(); ++i) {
            CheckStop();
            ++est_done;
            if (single_target && prog_ && (est_done % 25) == 0) prog_(est_done, std::max(est_done + 1, est_total));

            const auto& e = ents[i];
            if (e.is_directory()) continue;
            std::string full = pref + e.path;
            if (IsSkipped(full, cfg.skip_patterns)) continue;

            if (e.is_archive()) {
                Log(std::string(T(cfg.lang, "[NESTED] Scanning ", "[ВЛОЖЕННЫЙ] Скан ", "[ВКЛАДЕНИЙ] Скан ", "[ARCHIV] Scanne ")) + full + "...\r\n");
                ProcessRpfLevel(OpenChildSafe(arc, static_cast<int>(i)), full + "/", cfg,
                                patches, patch_paths, hi_rm, total_saved, total_tex, total_fast,
                                total_tex_skip, total_lods, hi_ytd, hi_ydr, hi_yft, errs,
                                est_done, est_total, single_target, depth + 1);
                continue;
            }
            if (!e.is_resource()) continue;

            if (cfg.clean_hi_ytd && IsPlusHiYtd(e.name)) {
                hi_rm.insert(ToLower(full)); ++hi_ytd;
                Log(std::string(T(cfg.lang, "[HI REMOVE] ", "[HI УДАЛЕНИЕ] ", "[HI ВИДАЛЕННЯ] ", "[HI ENTFERNEN] ")) + full + "\r\n");
                continue;
            }
            if (cfg.clean_hi_ydr && IsHiYdr(e.name)) {
                hi_rm.insert(ToLower(full)); ++hi_ydr;
                Log(std::string(T(cfg.lang, "[HI REMOVE] ", "[HI УДАЛЕНИЕ] ", "[HI ВИДАЛЕННЯ] ", "[HI ENTFERNEN] ")) + full + "\r\n");
                continue;
            }
            if (cfg.clean_hi_yft && IsHiYft(e.name)) {
                hi_rm.insert(ToLower(full)); ++hi_yft;
                Log(std::string(T(cfg.lang, "[HI REMOVE] ", "[HI УДАЛЕНИЕ] ", "[HI ВИДАЛЕННЯ] ", "[HI ENTFERNEN] ")) + full + "\r\n");
                continue;
            }

            auto l = ToLower(e.name);
            if (cfg.opt_ytd && EndsWith(l, ".ytd")) {
                if ((cfg.skip_hi_ytd || cfg.clean_hi_ytd) && IsPlusHiYtd(e.name)) continue;
                try {
                    rk::Bytes raw = arc.extract(static_cast<int>(i));
                    auto hdr = rk::rsc::Resource::load(raw);
                    auto dict = rk::read_ytd(raw);
                    uint64_t sv = 0; unsigned rs = 0, fs_c = 0, sk_t = 0;
                    bool chg = OptimizeDict(dict, cfg, sv, rs, fs_c, sk_t);
                    total_tex_skip += sk_t;
                    if (chg) {
                        total_saved += sv; total_tex += rs; total_fast += fs_c;
                        patches.push_back({full, rk::write_ytd(dict, rk::rsc::game_of("ytd", hdr.version)), true, dict.textures.size()});
                        patch_paths.insert(ToLower(full));
                        Log("[YTD] " + full + " | " + std::to_string(rs) +
                            T(cfg.lang, " tex, saved ", " текс., сжато ", " текс., зекономлено ", " Tex., gespart ") + FormatMiB(sv) + "\r\n");
                    }
                } catch (const StopError&) { throw; }
                catch (const std::exception& ex) { ++errs; Log("[YTD WARN] " + full + ": " + ex.what() + "\r\n"); }
            } else if ((cfg.opt_ydr_tex || cfg.replace_lod) && EndsWith(l, ".ydr")) {
                try {
                    rk::Bytes raw = arc.extract(static_cast<int>(i));
                    auto hdr = rk::rsc::Resource::load(raw);
                    auto drw = rk::read_ydr(raw);
                    bool chg = false;
                    uint64_t sv = 0; unsigned rs = 0, fs_c = 0, sk_t = 0;
                    if (cfg.opt_ydr_tex && drw.shader_group && drw.shader_group->textures) {
                        bool d_chg = OptimizeDict(*drw.shader_group->textures, cfg, sv, rs, fs_c, sk_t);
                        total_tex_skip += sk_t;
                        if (d_chg) {
                            total_saved += sv; total_tex += rs; total_fast += fs_c; chg = true;
                        }
                    }
                    bool lod_chg = false;
                    if (cfg.replace_lod && !drw.models(rk::Lod::High).empty() && !drw.models(rk::Lod::Medium).empty()) {
                        drw.models(rk::Lod::High) = drw.models(rk::Lod::Medium);
                        drw.compute_bounds();
                        ++total_lods; lod_chg = true; chg = true;
                    }
                    if (chg) {
                        patches.push_back({full, rk::write_ydr(drw, rk::rsc::game_of("ydr", hdr.version)), false, 0});
                        patch_paths.insert(ToLower(full));
                        Log("[YDR] " + full + (lod_chg ? " | High->Med LOD" : "") + (sv ? (" | -" + FormatMiB(sv)) : "") + "\r\n");
                    }
                } catch (const StopError&) { throw; }
                catch (const std::exception& ex) { ++errs; Log("[YDR WARN] " + full + ": " + ex.what() + "\r\n"); }
            }
        }
    }

    void VerifyRpfLevel(const rk::Rpf& arc, const std::string& pref,
                        const std::map<std::string, const RpfPatch*>& patch_map,
                        const std::set<std::string>& hi_rm, size_t& verified_cnt, unsigned depth = 0) const {
        if (depth > 32) return;
        const auto& ents = arc.entries();
        for (size_t i = 0; i < ents.size(); ++i) {
            CheckStop();
            const auto& e = ents[i];
            if (e.is_directory()) continue;
            std::string full = pref + e.path;
            std::string low = ToLower(full);
            if (e.is_archive()) {
                bool need = HasPrefixBelow(full, hi_rm);
                if (!need) {
                    std::string p = low + "/";
                    for (const auto& kv : patch_map) if (kv.first.compare(0, p.size(), p) == 0) { need = true; break; }
                }
                if (need) VerifyRpfLevel(OpenChildSafe(arc, static_cast<int>(i)), full + "/", patch_map, hi_rm, verified_cnt, depth + 1);
                continue;
            }
            if (e.is_resource() && hi_rm.count(low)) throw rk::Error("HI verify failed: still present " + full);
            auto it = patch_map.find(low);
            if (it != patch_map.end()) {
                rk::Bytes ex = arc.extract(static_cast<int>(i));
                if (it->second->is_ytd) {
                    if (rk::read_ytd(ex).textures.size() != it->second->tex_cnt) throw rk::Error("YTD verify mismatch: " + full);
                } else (void)rk::read_ydr(ex);
                ++verified_cnt;
            }
        }
    }
};

inline int OptimizerEngine::RunUnified(const std::vector<fs::path>& raw_inputs, const fs::path& out_dir, const OptimizeConfig& cfg) {
    auto t_start = std::chrono::steady_clock::now();
    struct Target { fs::path in_file, rel_path; };
    std::vector<Target> targets;
    for (const auto& p : raw_inputs) {
        if (!fs::exists(p)) continue;
        if (fs::is_directory(p)) {
            if (!out_dir.empty() && !cfg.in_place && IsSameOrInside(out_dir, p) &&
                ToLower(fs::absolute(out_dir).lexically_normal().generic_string()) !=
                ToLower(fs::absolute(p).lexically_normal().generic_string()))
                throw rk::Error(T(cfg.lang, "Output folder cannot be inside input folder",
                    "Папка вывода не может быть внутри входной", "Тека виводу не може бути всередині вхідної",
                    "Zielordner darf nicht im Quellordner liegen"));
            std::error_code ec;
            for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec; it.increment(ec)) {
                CheckStop();
                if (!it->is_regular_file(ec)) continue;
                auto ext = ToLower(it->path().extension().string());
                if (ext == ".rpf" || ext == ".ytd" || ext == ".ydr") {
                    fs::path rel = fs::relative(it->path(), p, ec);
                    if (ec || rel.empty() || rel.is_absolute()) rel = it->path().filename();
                    targets.push_back({it->path(), rel});
                }
            }
        } else targets.push_back({p, p.filename()});
    }
    std::sort(targets.begin(), targets.end(), [](const Target& a, const Target& b) { return a.in_file < b.in_file; });
    targets.erase(std::unique(targets.begin(), targets.end(), [](const Target& a, const Target& b) {
        return ToLower(fs::absolute(a.in_file).lexically_normal().generic_string()) ==
               ToLower(fs::absolute(b.in_file).lexically_normal().generic_string());
    }), targets.end());

    if (targets.empty()) {
        Log(std::string(T(cfg.lang, "[WARN] No .rpf, .ytd, or .ydr files found.\r\n",
            "[ВНИМАНИЕ] Файлы .rpf, .ytd или .ydr не найдены.\r\n",
            "[УВАГА] Файли .rpf, .ytd або .ydr не знайдено.\r\n",
            "[WARNUNG] Keine .rpf-, .ytd- oder .ydr-Dateien gefunden.\r\n")));
        return 1;
    }

    Log(std::string(T(cfg.lang, "[SCAN] Files to process: ", "[СКАН] Файлов к обработке: ",
        "[СКАН] Файлів до обробки: ", "[SCAN] Zu verarbeitende Dateien: ")) + std::to_string(targets.size()) + "\r\n");

    std::set<std::string> reserved;
    uint64_t total_saved = 0, arch_before = 0, arch_after = 0;
    uint64_t files_before = 0, files_after = 0;
    unsigned total_tex = 0, total_fast = 0, total_tex_skip = 0, total_lods = 0;
    unsigned hi_ytd = 0, hi_ydr = 0, hi_yft = 0;
    unsigned written = 0, unchanged = 0, skipped_files = 0, errs = 0;
    unsigned cnt_rpf = 0, cnt_ytd = 0, cnt_ydr = 0, total_patches = 0;
    size_t done = 0;
    bool single_target = (targets.size() == 1);

    for (const auto& t : targets) {
        CheckStop();
        const auto& file = t.in_file;
        if (IsSkipped(file.string(), cfg.skip_patterns)) {
            ++skipped_files;
            Log(std::string(T(cfg.lang, "[SKIP] ", "[ПРОПУСК] ", "[ПРОПУСК] ", "[ÜBERSPRUNGEN] ")) + file.filename().string() + "\r\n");
            if (prog_) prog_(++done, targets.size());
            continue;
        }
        auto ext = ToLower(file.extension().string());
        fs::path desired = (cfg.in_place && out_dir.empty()) ? file : (out_dir.empty() ? file : out_dir / t.rel_path);
        fs::path dest = cfg.dry_run ? desired : UniqueOutPath(desired, reserved, cfg.in_place && out_dir.empty());
        fs::path tmp = dest.string() + ".gtavcomp.tmp";

        try {
            if (ext == ".ytd") {
                ++cnt_ytd;
                if (cfg.clean_hi_ytd && IsPlusHiYtd(file.filename().string())) {
                    ++hi_ytd;
                    Log("[HI OMIT] " + file.filename().string() + "\r\n");
                } else if (cfg.skip_hi_ytd && IsPlusHiYtd(file.filename().string())) {
                    ++unchanged;
                    Log("[PROTECT] " + file.filename().string() + "\r\n");
                } else if (cfg.opt_ytd) {
                    uint64_t src_sz = fs::file_size(file);
                    rk::Bytes raw = rk::rsc::read_file(file.string());
                    auto hdr = rk::rsc::Resource::load(raw);
                    auto dict = rk::read_ytd(raw);
                    uint64_t sv = 0; unsigned rs = 0, fs_c = 0, sk_t = 0;
                    bool chg = OptimizeDict(dict, cfg, sv, rs, fs_c, sk_t);
                    total_tex_skip += sk_t;
                    if (chg) {
                        total_saved += sv; total_tex += rs; total_fast += fs_c; ++total_patches;
                        if (!cfg.dry_run) {
                            if (!dest.parent_path().empty()) fs::create_directories(dest.parent_path());
                            rk::rsc::write_file(tmp.string(), rk::write_ytd(dict, rk::rsc::game_of("ytd", hdr.version)));
                            if (rk::read_ytd(rk::rsc::read_file(tmp.string())).textures.size() != dict.textures.size())
                                throw rk::Error("YTD verify failed");
                            if (!SafeAtomicRename(tmp, dest)) throw rk::Error("Rename failed: " + dest.string());
                            uint64_t out_sz = fs::file_size(dest);
                            files_before += src_sz; files_after += out_sz;
                            ++written;
                        }
                        Log("[YTD] " + file.filename().string() + " | " + std::to_string(rs) + " tex | -" + FormatMiB(sv) + "\r\n");
                    } else ++unchanged;
                } else ++unchanged;
            } else if (ext == ".ydr") {
                ++cnt_ydr;
                if (cfg.clean_hi_ydr && IsHiYdr(file.filename().string())) {
                    ++hi_ydr; Log("[HI OMIT] " + file.filename().string() + "\r\n");
                } else if (cfg.opt_ydr_tex || cfg.replace_lod) {
                    uint64_t src_sz = fs::file_size(file);
                    rk::Bytes raw = rk::rsc::read_file(file.string());
                    auto hdr = rk::rsc::Resource::load(raw);
                    auto drw = rk::read_ydr(raw);
                    bool chg = false;
                    if (cfg.opt_ydr_tex && drw.shader_group && drw.shader_group->textures) {
                        uint64_t sv = 0; unsigned rs = 0, fs_c = 0, sk_t = 0;
                        bool d_chg = OptimizeDict(*drw.shader_group->textures, cfg, sv, rs, fs_c, sk_t);
                        total_tex_skip += sk_t;
                        if (d_chg) {
                            total_saved += sv; total_tex += rs; total_fast += fs_c; chg = true;
                        }
                    }
                    if (cfg.replace_lod && !drw.models(rk::Lod::High).empty() && !drw.models(rk::Lod::Medium).empty()) {
                        drw.models(rk::Lod::High) = drw.models(rk::Lod::Medium);
                        drw.compute_bounds();
                        ++total_lods; chg = true;
                    }
                    if (chg) {
                        ++total_patches;
                        if (!cfg.dry_run) {
                            if (!dest.parent_path().empty()) fs::create_directories(dest.parent_path());
                            rk::rsc::write_file(tmp.string(), rk::write_ydr(drw, rk::rsc::game_of("ydr", hdr.version)));
                            (void)rk::read_ydr(rk::rsc::read_file(tmp.string()));
                            if (!SafeAtomicRename(tmp, dest)) throw rk::Error("Rename failed: " + dest.string());
                            uint64_t out_sz = fs::file_size(dest);
                            files_before += src_sz; files_after += out_sz;
                            ++written;
                        }
                        Log("[YDR] " + file.filename().string() + " | OK\r\n");
                    } else ++unchanged;
                } else ++unchanged;
            } else if (ext == ".rpf") {
                ++cnt_rpf;
                Log(std::string(T(cfg.lang, "[RPF] Opening ", "[RPF] Открытие ", "[RPF] Відкриття ", "[RPF] Öffne ")) + file.filename().string() + "...\r\n");
                uint64_t src_sz = fs::file_size(file);
                rk::RpfEncryption src_enc = rk::RpfEncryption::Open;
                std::vector<RpfPatch> patches;
                std::set<std::string> hi_rm, patch_paths;
                size_t est_done = 0, est_total = 0;

                {
                    rk::Rpf src = rk::Rpf::open(file.string());
                    src_enc = src.encryption();
                    ProcessRpfLevel(src, "", cfg, patches, patch_paths, hi_rm, total_saved,
                                    total_tex, total_fast, total_tex_skip, total_lods,
                                    hi_ytd, hi_ydr, hi_yft, errs, est_done, est_total, single_target);

                    total_patches += static_cast<unsigned>(patches.size());
                    if (patches.empty() && hi_rm.empty()) {
                        ++unchanged;
                        Log(std::string(T(cfg.lang, "[KEEP] ", "[БЕЗ ИЗМЕНЕНИЙ] ", "[БЕЗ ЗМІН] ", "[UNVERÄNDERT] ")) + file.filename().string() + "\r\n");
                    } else if (cfg.dry_run) {
                        Log("[DRY-RUN] " + file.filename().string() + " | patches=" + std::to_string(patches.size()) +
                            ", HI=" + std::to_string(hi_rm.size()) + "\r\n");
                    } else {
                        Log(std::string(T(cfg.lang, "[REBUILD] Packing archive (", "[ПЕРЕСБОРКА] Запись архива (",
                            "[ПЕРЕЗБИРАННЯ] Запис архіву (", "[NEUBAU] Packe Archiv (")) +
                            std::to_string(patches.size()) + " patches, " + std::to_string(hi_rm.size()) + " HI)...\r\n");
                        rk::RpfBuilder bld = BuildCleanRpf(src, "", hi_rm, patch_paths);
                        for (auto& pt : patches) {
                            std::string rem = pt.path;
                            ResolveNested(bld, rem)->add_file(rem, std::move(pt.data));
                        }
                        if (!dest.parent_path().empty()) fs::create_directories(dest.parent_path());
                        rk::RpfWriteOptions wo; wo.encryption = src_enc; wo.name = dest.filename().string();
                        CheckStop();
                        bld.save(tmp.string(), wo);
                    }
                }

                if (!cfg.dry_run && (!patches.empty() || !hi_rm.empty())) {
                    Log(T(cfg.lang, "[VERIFY] Checking archive integrity...\r\n",
                        "[ПРОВЕРКА] Проверка целостности архива...\r\n",
                        "[ПЕРЕВІРКА] Перевірка цілісності архіву...\r\n",
                        "[PRÜFUNG] Prüfe Archiv-Integrität...\r\n"));
                    {
                        rk::Rpf ver = OpenTempRpfForVerify(tmp, dest.filename().string(), src_enc);
                        if (ver.encryption() != src_enc) throw rk::Error("Encryption mismatch after rebuild");
                        std::map<std::string, const RpfPatch*> pmap;
                        for (const auto& pt : patches) pmap[ToLower(pt.path)] = &pt;
                        size_t vcnt = 0;
                        VerifyRpfLevel(ver, "", pmap, hi_rm, vcnt);
                        if (vcnt != patches.size()) throw rk::Error("Not all patched entries verified");
                    }
                    CheckStop();
                    if (!SafeAtomicRename(tmp, dest)) throw rk::Error("File locked: " + dest.string());
                    uint64_t out_sz = fs::file_size(dest);
                    arch_before += src_sz; arch_after += out_sz;
                    files_before += src_sz; files_after += out_sz;
                    ++written;
                    Log(std::string(T(cfg.lang, "[DONE] Saved ", "[ГОТОВО] Сохранён ", "[ГОТОВО] Збережено ", "[FERTIG] Gespeichert ")) +
                        t.rel_path.string() + " (" + FormatMiB(src_sz) + " -> " + FormatMiB(out_sz) + ")\r\n");
                }
            }
        } catch (const StopError&) {
            std::error_code ec; fs::remove(tmp, ec); throw;
        } catch (const std::exception& e) {
            std::error_code ec; fs::remove(tmp, ec); ++errs;
            Log("[ERROR] " + file.filename().string() + ": " + e.what() + "\r\n");
        }
        if (prog_) prog_(++done, targets.size());
    }

    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_start).count();
    double sec = static_cast<double>(ms) / 1000.0;
    double tex_rate = (sec > 0.05) ? (static_cast<double>(total_tex) / sec) : 0.0;
    double pct = (files_before > 0 && files_before >= files_after)
        ? (100.0 * static_cast<double>(files_before - files_after) / static_cast<double>(files_before)) : 0.0;
    char rate_buf[64], pct_buf[64];
    std::snprintf(rate_buf, sizeof(rate_buf), "%.1f tex/s", tex_rate);
    std::snprintf(pct_buf, sizeof(pct_buf), "%.1f%%", pct);

    unsigned total_hi = hi_ytd + hi_ydr + hi_yft;
    std::string elapsed = FormatDuration(ms);
    std::string arch_line = (arch_before > 0)
        ? (FormatMiB(arch_before) + " -> " + FormatMiB(arch_after) + " (-" + FormatMiB(arch_before - arch_after) + ")") : "-";
    std::string disk_line = (files_before > 0)
        ? (FormatMiB(files_before) + " -> " + FormatMiB(files_after) + " (-" + FormatMiB(files_before - files_after) + ", -" + pct_buf + ")") : "-";

    if (cfg.lang == 1) {
        Log("\r\n================ ИТОГОВЫЙ ОТЧЁТ ================\r\n"
            "Время: " + elapsed + (cfg.dry_run ? " [DRY-RUN]\r\n" : "\r\n") +
            "Файлов: " + std::to_string(targets.size()) + " (RPF: " + std::to_string(cnt_rpf) +
                ", YTD: " + std::to_string(cnt_ytd) + ", YDR: " + std::to_string(cnt_ydr) + ")\r\n"
            "Записано: " + std::to_string(written) + " | Без изм.: " + std::to_string(unchanged) +
                " | Пропущено: " + std::to_string(skipped_files) + " | Ошибок: " + std::to_string(errs) + "\r\n"
            "Патчей ресурсов: " + std::to_string(total_patches) + " | High->Med LOD: " + std::to_string(total_lods) + "\r\n"
            "Текстур сжато: " + std::to_string(total_tex) + " (Fast Mip: " + std::to_string(total_fast) +
                ", Проп.: " + std::to_string(total_tex_skip) + ", " + rate_buf + ")\r\n"
            "Удалено HI: " + std::to_string(total_hi) + " (+hi YTD: " + std::to_string(hi_ytd) +
                ", _hi YDR: " + std::to_string(hi_ydr) + ", _hi YFT: " + std::to_string(hi_yft) + ")\r\n"
            "Сэкономлено на текстурах: " + FormatMiB(total_saved) + "\r\n"
            "RPF архивы: " + arch_line + "\r\n"
            "Итого на диске: " + disk_line + "\r\n"
            "================================================\r\n");
    } else if (cfg.lang == 2) {
        Log("\r\n================ ПІДСУМКОВИЙ ЗВІТ ===============\r\n"
            "Час: " + elapsed + (cfg.dry_run ? " [DRY-RUN]\r\n" : "\r\n") +
            "Файлів: " + std::to_string(targets.size()) + " (RPF: " + std::to_string(cnt_rpf) +
                ", YTD: " + std::to_string(cnt_ytd) + ", YDR: " + std::to_string(cnt_ydr) + ")\r\n"
            "Записано: " + std::to_string(written) + " | Без змін: " + std::to_string(unchanged) +
                " | Пропущено: " + std::to_string(skipped_files) + " | Помилок: " + std::to_string(errs) + "\r\n"
            "Патчів ресурсів: " + std::to_string(total_patches) + " | High->Med LOD: " + std::to_string(total_lods) + "\r\n"
            "Текстур стиснуто: " + std::to_string(total_tex) + " (Fast Mip: " + std::to_string(total_fast) +
                ", Проп.: " + std::to_string(total_tex_skip) + ", " + rate_buf + ")\r\n"
            "Видалено HI: " + std::to_string(total_hi) + " (+hi YTD: " + std::to_string(hi_ytd) +
                ", _hi YDR: " + std::to_string(hi_ydr) + ", _hi YFT: " + std::to_string(hi_yft) + ")\r\n"
            "Зекономлено на текстурах: " + FormatMiB(total_saved) + "\r\n"
            "RPF архіви: " + arch_line + "\r\n"
            "Разом на диску: " + disk_line + "\r\n"
            "================================================\r\n");
    } else if (cfg.lang == 3) {
        Log("\r\n================ ZUSAMMENFASSUNG ===============\r\n"
            "Dauer: " + elapsed + (cfg.dry_run ? " [DRY-RUN]\r\n" : "\r\n") +
            "Dateien: " + std::to_string(targets.size()) + " (RPF: " + std::to_string(cnt_rpf) +
                ", YTD: " + std::to_string(cnt_ytd) + ", YDR: " + std::to_string(cnt_ydr) + ")\r\n"
            "Geschrieben: " + std::to_string(written) + " | Unverändert: " + std::to_string(unchanged) +
                " | Überspr.: " + std::to_string(skipped_files) + " | Fehler: " + std::to_string(errs) + "\r\n"
            "Asset-Patches: " + std::to_string(total_patches) + " | High->Med LOD: " + std::to_string(total_lods) + "\r\n"
            "Texturen verkleinert: " + std::to_string(total_tex) + " (Fast Mip: " + std::to_string(total_fast) +
                ", Überspr.: " + std::to_string(total_tex_skip) + ", " + rate_buf + ")\r\n"
            "HI entfernt: " + std::to_string(total_hi) + " (+hi YTD: " + std::to_string(hi_ytd) +
                ", _hi YDR: " + std::to_string(hi_ydr) + ", _hi YFT: " + std::to_string(hi_yft) + ")\r\n"
            "Gesparte Texturdaten: " + FormatMiB(total_saved) + "\r\n"
            "RPF-Archive: " + arch_line + "\r\n"
            "Gesamt auf Datenträger: " + disk_line + "\r\n"
            "================================================\r\n");
    } else {
        Log("\r\n=================== SUMMARY ====================\r\n"
            "Elapsed time: " + elapsed + (cfg.dry_run ? " [DRY-RUN]\r\n" : "\r\n") +
            "Targets: " + std::to_string(targets.size()) + " (RPF: " + std::to_string(cnt_rpf) +
                ", YTD: " + std::to_string(cnt_ytd) + ", YDR: " + std::to_string(cnt_ydr) + ")\r\n"
            "Written: " + std::to_string(written) + " | Unchanged: " + std::to_string(unchanged) +
                " | Skipped: " + std::to_string(skipped_files) + " | Errors/Warns: " + std::to_string(errs) + "\r\n"
            "Asset patches: " + std::to_string(total_patches) + " | High->Med LOD: " + std::to_string(total_lods) + "\r\n"
            "Textures resized: " + std::to_string(total_tex) + " (Fast Mip: " + std::to_string(total_fast) +
                ", Untouched: " + std::to_string(total_tex_skip) + ", " + rate_buf + ")\r\n"
            "HI removed: " + std::to_string(total_hi) + " (+hi YTD: " + std::to_string(hi_ytd) +
                ", _hi YDR: " + std::to_string(hi_ydr) + ", _hi YFT: " + std::to_string(hi_yft) + ")\r\n"
            "Texture payload saved: " + FormatMiB(total_saved) + "\r\n"
            "RPF archives: " + arch_line + "\r\n"
            "Total disk delta: " + disk_line + "\r\n"
            "================================================\r\n");
    }
    return errs == 0 ? 0 : 2;
}

inline std::vector<BloatItem> OptimizerEngine::AnalyzeBloat(const std::vector<fs::path>& raw_inputs, const std::vector<std::string>& skips, int lang) {
    std::vector<fs::path> files;
    for (const auto& p : raw_inputs) {
        if (!fs::exists(p)) continue;
        if (fs::is_directory(p)) {
            std::error_code ec;
            for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec; it.increment(ec)) {
                CheckStop();
                if (!it->is_regular_file(ec)) continue;
                auto ext = ToLower(it->path().extension().string());
                if (ext == ".rpf" || ext == ".ytd" || ext == ".ydr" || ext == ".yft" || ext == ".ydd") files.push_back(it->path());
            }
        } else files.push_back(p);
    }

    std::vector<BloatItem> items;
    std::mutex mtx;
    std::atomic<uint64_t> cnt_4k{0}, cnt_2k{0}, cnt_hi{0};
    size_t done = 0;

    auto rec_tex = [&](const rk::Texture& t, const std::string& owner, const std::string& disk) {
        uint32_t md = std::max(t.width, t.height);
        if (md >= 4096u) ++cnt_4k; else if (md >= 2048u) ++cnt_2k;
        if (md >= 1024u || t.data.size() >= 1024ull * 1024ull) {
            std::lock_guard<std::mutex> lk(mtx);
            items.push_back({"Texture", FormatMiB(t.data.size()),
                std::to_string(t.width) + "x" + std::to_string(t.height) + " " + rk::texture_format_name(t.format),
                owner + " -> " + t.name, disk, t.data.size()});
        }
    };

    for (const auto& f : files) {
        CheckStop();
        if (IsSkipped(f.string(), skips)) { if (prog_) prog_(++done, files.size()); continue; }
        std::error_code ec; uint64_t fsz = fs::file_size(f, ec);
        auto ext = ToLower(f.extension().string());
        try {
            if (ext == ".rpf") {
                Log(std::string(T(lang, "[ANALYZE] ", "[АНАЛИЗ] ", "[АНАЛІЗ] ", "[ANALYSE] ")) + f.filename().string() + "...\r\n");
                { std::lock_guard<std::mutex> lk(mtx); items.push_back({"RPF", FormatMiB(fsz), "RPF", f.string(), f.string(), fsz}); }
                rk::Rpf arc = rk::Rpf::open(f.string());
                struct YtdJob { std::string path; rk::Bytes raw; uint64_t sz; };
                std::vector<YtdJob> ytd_jobs;
                std::function<void(const rk::Rpf&, const std::string&, unsigned)> scan = [&](const rk::Rpf& a, const std::string& pref, unsigned d) {
                    if (d > 32) return;
                    for (size_t i = 0; i < a.entries().size(); ++i) {
                        CheckStop();
                        const auto& e = a.entries()[i];
                        if (e.is_directory()) continue;
                        std::string fp = pref + e.path;
                        if (IsSkipped(fp, skips)) continue;
                        try {
                            if (e.is_archive()) { scan(OpenChildSafe(a, static_cast<int>(i)), fp + "/", d + 1); continue; }
                            if (!e.is_resource()) continue;
                            if (IsPlusHiYtd(e.name) || IsHiYdr(e.name) || IsHiYft(e.name)) ++cnt_hi;
                            auto l = ToLower(e.name);
                            if (EndsWith(l, ".ytd")) ytd_jobs.push_back({fp, a.extract(static_cast<int>(i)), e.size()});
                            else if ((EndsWith(l, ".ydr") || EndsWith(l, ".yft") || EndsWith(l, ".ydd")) && e.size() >= 256ull * 1024ull) {
                                std::lock_guard<std::mutex> lk(mtx);
                                std::string k = EndsWith(l, ".ydr") ? "YDR" : (EndsWith(l, ".yft") ? "YFT" : "YDD");
                                items.push_back({k, FormatMiB(e.size()), k, fp, f.string(), e.size()});
                            }
                        } catch (const StopError&) { throw; }
                        catch (...) {}
                    }
                };
                scan(arc, f.string() + " -> ", 0);

                std::atomic<size_t> next_j{0}; std::atomic<bool> stop_j{false};
                auto run_j = [&]() {
                    while (!stop_j.load(std::memory_order_relaxed)) {
                        if (IsStopped()) { stop_j = true; break; }
                        size_t j = next_j.fetch_add(1, std::memory_order_relaxed);
                        if (j >= ytd_jobs.size()) break;
                        try {
                            auto dict = rk::read_ytd(ytd_jobs[j].raw);
                            for (const auto& t : dict.textures) rec_tex(t, ytd_jobs[j].path, f.string());
                            if (ytd_jobs[j].sz >= 512ull * 1024ull) {
                                std::lock_guard<std::mutex> lk(mtx);
                                items.push_back({"YTD", FormatMiB(ytd_jobs[j].sz), std::to_string(dict.textures.size()) + " tex",
                                    ytd_jobs[j].path, f.string(), ytd_jobs[j].sz});
                            }
                        } catch (...) {}
                    }
                };
                unsigned nw = Workers(ytd_jobs.size());
                if (nw <= 1u) run_j();
                else {
                    std::vector<std::thread> pool;
                    for (unsigned w = 1; w < nw; ++w) pool.emplace_back(run_j);
                    run_j();
                    for (auto& t : pool) t.join();
                    if (stop_j || IsStopped()) throw StopError();
                }
            } else if (ext == ".ytd") {
                if (IsPlusHiYtd(f.filename().string())) ++cnt_hi;
                auto dict = rk::read_ytd(rk::rsc::read_file(f.string()));
                for (const auto& t : dict.textures) rec_tex(t, f.string(), f.string());
                items.push_back({"YTD", FormatMiB(fsz), std::to_string(dict.textures.size()) + " tex", f.string(), f.string(), fsz});
            } else if (ext == ".ydr" || ext == ".yft" || ext == ".ydd") {
                if (IsHiYdr(f.filename().string()) || IsHiYft(f.filename().string())) ++cnt_hi;
                items.push_back({ToLower(ext.substr(1)), FormatMiB(fsz), "Model", f.string(), f.string(), fsz});
            }
        } catch (const StopError&) { throw; }
        catch (...) {}
        if (prog_) prog_(++done, files.size());
    }

    std::sort(items.begin(), items.end(), [](const BloatItem& a, const BloatItem& b) { return a.bytes > b.bytes; });
    if (items.size() > 250) items.resize(250);
    Log(std::string(T(lang, "[ANALYZE] Scanned ", "[АНАЛИЗ] Проверено ", "[АНАЛІЗ] Перевірено ", "[ANALYSE] Geprüft ")) +
        std::to_string(files.size()) + " | 4K+: " + std::to_string(cnt_4k.load()) +
        " | 2K: " + std::to_string(cnt_2k.load()) + " | +hi/_hi: " + std::to_string(cnt_hi.load()) + "\r\n");
    return items;
}

inline void OptimizerEngine::InspectYtd(const fs::path& file, int lang) {
    auto dict = rk::read_ytd(rk::rsc::read_file(file.string()));
    Log("=== YTD: " + file.filename().string() + " (" + std::to_string(dict.textures.size()) +
        T(lang, " textures) ===\r\n", " текстур) ===\r\n", " текстур) ===\r\n", " Texturen) ===\r\n"));
    for (const auto& t : dict.textures) {
        Log("  " + t.name + " | " + std::to_string(t.width) + "x" + std::to_string(t.height) + " | " +
            rk::texture_format_name(t.format) + " | mips=" + std::to_string(t.levels) + " | " + FormatMiB(t.data.size()) + "\r\n");
    }
}

inline void OptimizerEngine::ExportYtd(const fs::path& file, const fs::path& out_dir, int lang) {
    fs::create_directories(out_dir);
    auto dict = rk::read_ytd(rk::rsc::read_file(file.string()));
    std::set<std::string> used;
    for (size_t i = 0; i < dict.textures.size(); ++i) {
        CheckStop();
        const auto& t = dict.textures[i];
        std::string base = SanitizeName(t.name, i), uniq = base;
        for (unsigned k = 2; !used.insert(ToLower(uniq)).second; ++k) uniq = base + "_" + std::to_string(k);
        rk::rsc::write_file((out_dir / (uniq + ".dds")).string(), rk::write_dds(t));
        rk::rsc::write_file((out_dir / (uniq + ".png")).string(), rk::write_png(rk::decode_texture(t, 0)));
        Log(std::string(T(lang, "[EXPORT] ", "[ЭКСПОРТ] ", "[ЕКСПОРТ] ", "[EXPORT] ")) + uniq + " (" + std::to_string(t.width) + "x" + std::to_string(t.height) + ")\r\n");
        if (prog_) prog_(i + 1, dict.textures.size());
    }
}

inline void OptimizerEngine::ListRpf(const fs::path& file, int) {
    rk::Rpf arc = rk::Rpf::open(file.string());
    std::function<void(const rk::Rpf&, const std::string&)> dump = [&](const rk::Rpf& a, const std::string& pref) {
        for (size_t i = 0; i < a.entries().size(); ++i) {
            CheckStop();
            const auto& e = a.entries()[i];
            if (e.is_directory()) continue;
            Log("  " + pref + e.path + " (" + std::to_string(e.size()) + " B)\r\n");
            if (e.is_archive()) dump(OpenChildSafe(a, static_cast<int>(i)), pref + e.path + "/");
        }
    };
    Log("=== RPF: " + file.filename().string() + " ===\r\n");
    dump(arc, "");
}

inline void OptimizerEngine::ExtractAllRpf(const fs::path& file, const fs::path& out_dir, int lang) {
    rk::Rpf arc = rk::Rpf::open(file.string());
    std::function<void(const rk::Rpf&, int, const fs::path&)> ex = [&](const rk::Rpf& a, int dir, const fs::path& dst) {
        fs::create_directories(dst);
        for (int c : a.children(dir)) {
            CheckStop();
            const auto& e = a.entries().at(static_cast<size_t>(c));
            if (!IsSafeName(e.name)) throw rk::Error("Unsafe entry name refused: " + e.name);
            if (e.is_directory()) { ex(a, c, dst / e.name); continue; }
            if (e.is_archive()) { ex(OpenChildSafe(a, c), 0, dst / e.name); continue; }
            rk::rsc::write_file((dst / e.name).string(), a.extract(c));
        }
    };
    ex(arc, 0, out_dir);
    Log(std::string(T(lang, "[EXTRACT] Unpacked to ", "[РАСПАКОВКА] Извлечено в ",
        "[РОЗПАКУВАННЯ] Розпаковано в ", "[ENTPACKT] Entpackt nach ")) + out_dir.string() + "\r\n");
}
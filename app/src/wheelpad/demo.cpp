// WheelPad app - A simulated WheelPad, for host snapshots and tests.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// It runs WheelPad's real control service (payload/wheelpad_ctl.c) on an
// in-memory folder seeded with the built-in presets, so every screen shows what
// the console would. The wheel turns back and forth on its own, one step per
// INPUT request, so pictures are the same on every run.

#include "wheelpad/link.hpp"
#include "wheelpad/shared.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace hui::wheelpad
{

namespace
{

constexpr const char *kDemoTitle = "PPSA99016"; // the Mario Kart preset lists it

class DemoTransport final : public Transport
{
  public:
    DemoTransport()
    {
        for (std::size_t i = 0; i < BUILTIN_PRESET_COUNT; ++i)
            files_[std::string("presets/") + BUILTIN_PRESETS[i].name + ".conf"] =
                BUILTIN_PRESETS[i].text;
        files_["wheelpad.conf"] = "preset = auto\nsend_hz = 125\n";
        store_.ctx = this;
        store_.read = &DemoTransport::read;
        store_.write = &DemoTransport::write;
        store_.remove = &DemoTransport::remove;
        store_.list = &DemoTransport::list;
        store_.status = &DemoTransport::status;
        store_.stop = [](void *) {};
        store_.changed = [](void *) {};
    }

    std::string exchange(std::string_view request) override
    {
        if (request.substr(0, 5) == "INPUT")
            ++step_;
        static char out[32768];
        const std::size_t n = wheelpad_ctl_handle(&store_, request.data(), request.size(), out,
                                                  sizeof(out));
        return std::string(out, n);
    }

    bool push(int, std::string_view) override
    {
        return true;
    }

    bool synchronous() const override
    {
        return true;
    }

  private:
    static DemoTransport &self(void *ctx)
    {
        return *static_cast<DemoTransport *>(ctx);
    }

    static int read(void *ctx, const char *file, char *buf, size_t cap)
    {
        const auto found = self(ctx).files_.find(file);
        if (found == self(ctx).files_.end() || cap == 0)
            return -1;
        const std::size_t n = std::min(found->second.size(), cap - 1);
        std::memcpy(buf, found->second.data(), n);
        buf[n] = '\0';
        return static_cast<int>(n);
    }

    static int write(void *ctx, const char *file, const char *text)
    {
        self(ctx).files_[file] = text;
        return 0;
    }

    static int remove(void *ctx, const char *file)
    {
        return self(ctx).files_.erase(file) != 0 ? 0 : -1;
    }

    static int list(void *ctx, char names[][PRESET_NAME_LEN], int max)
    {
        int n = 0;
        for (const auto &[file, text] : self(ctx).files_)
        {
            if (n < max && file.rfind("presets/", 0) == 0 && file.size() > 13)
                std::snprintf(names[n++], PRESET_NAME_LEN, "%.*s",
                              static_cast<int>(file.size() - 13), file.c_str() + 8);
        }
        return n;
    }

    // What WheelPad would report: the preset auto picks (or the forced one), a
    // wheel turning slowly, the gas half down.
    static void status(void *ctx, wheelpad_status *st)
    {
        DemoTransport &demo = self(ctx);
        std::memset(st, 0, sizeof(*st));
        st->wheel = 1;
        std::snprintf(st->title, sizeof(st->title), "%s", kDemoTitle);
        st->reports_per_s = 250;

        wheelpad_conf conf{}; // WHEELPAD_CONF_DEFAULT is a C compound literal
        std::snprintf(conf.preset, sizeof(conf.preset), "auto");
        conf.send_hz = 125;
        const auto conf_file = demo.files_.find("wheelpad.conf");
        if (conf_file != demo.files_.end())
            wheelpad_conf_parse(conf_file->second.c_str(), &conf);
        std::snprintf(st->mode, sizeof(st->mode), "%s", conf.preset);

        static wheel_preset presets[WHEELPAD_CTL_MAX_PRESETS];
        int n = 0;
        int forced = -1;
        for (const auto &[file, text] : demo.files_)
        {
            if (n == WHEELPAD_CTL_MAX_PRESETS || file.rfind("presets/", 0) != 0 || file.size() <= 13)
                continue;
            const std::string name = file.substr(8, file.size() - 13);
            preset_defaults(&presets[n], name.c_str());
            preset_parse(text.c_str(), &presets[n], nullptr, 0);
            if (name == conf.preset)
                forced = n;
            ++n;
        }
        const int active = forced >= 0 ? forced : preset_for_title(presets, n, st->title);
        if (n > 0)
            std::snprintf(st->active, sizeof(st->active), "%s", presets[active].name);

        // The wheel: 25 degrees each way, turning; the gas pressed half way; the
        // right paddle held now and then.
        const double phase = demo.step_ * 0.08;
        const double degrees = 25.0 * std::sin(phase);
        st->in.steer = static_cast<uint16_t>(32768.0 + degrees * 65536.0 / 900.0);
        st->in.steer_rate = static_cast<int16_t>(25.0 * 0.08 * 60.0 * std::cos(phase));
        st->in.pedal[0] = 32768;
        st->in.pedal[1] = 0;
        st->in.held = (demo.step_ / 30) % 2 != 0 ? SRC_BIT(SRC_RIGHT_PADDLE) : 0;
        if (n > 0)
            wheel_map(&st->in, &presets[active], &st->pad);
    }

    std::map<std::string, std::string> files_;
    ctl_store store_{};
    unsigned step_ = 12; // a little right of centre in the first picture
};

} // namespace

std::unique_ptr<Transport> make_demo_transport()
{
    return std::make_unique<DemoTransport>();
}

} // namespace hui::wheelpad

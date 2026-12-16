// WheelPad app - Talking to WheelPad's control service without blocking a frame.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// WheelPad (the ELF) answers on 127.0.0.1:47329, one request per connection
// (payload/wheelpad_ctl.h has the protocol). Requests go out on a worker
// thread; a screen queues one with ask() and reads the answer in a later
// frame with answered(). Link also keeps what every screen shares: whether
// WheelPad runs, its status, the presets and, while a screen wants it, the
// live wheel.

#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <string_view>
#include <vector>

namespace hui::wheelpad
{

constexpr int kPort = 47329;
constexpr int kLoaderPort = 9021; // etaHEN's ELF loader

// ---- replies (pure: tested on the PC) -------------------------------------------

struct Reply
{
    bool answered = false; // false: nothing listens, WheelPad does not run
    bool ok = false;       // the first line was "OK"
    std::string error;     // the reason after "ERR"
    std::string body;      // the lines after the first
};
Reply parse_reply(std::string_view raw);

struct Status
{
    std::string version;
    bool wheel = false;
    std::string title;  // running game, "" if none
    std::string preset; // in use now
    std::string mode;   // "auto" or the preset that is forced
    int rate = 0;       // wheel reports a second
};
bool parse_status(std::string_view body, Status *status);

struct Input
{
    bool wheel = false;
    int steer = 0; // tenths of a degree from centre, + = right
    int rate = 0;  // degrees a second the wheel turns
    int gas = 0, brake = 0, clutch = 0; // percent
    std::uint32_t held = 0;             // the wheel's buttons, by source (SRC_BIT)
    std::uint32_t buttons = 0;          // what the DualSense gets (PAD_*)
    int lx = 128, ly = 128, rx = 128, ry = 128, l2 = 0, r2 = 0;
};
bool parse_input(std::string_view body, Input *input);

struct PresetEntry
{
    std::string name;
    std::vector<std::string> titles;
};
std::vector<PresetEntry> parse_list(std::string_view body);

// <0, 0, >0 like strcmp, for "3.0.0"-style versions; "" is the oldest.
int compare_versions(std::string_view a, std::string_view b);

// ---- transport ----------------------------------------------------------------

class Transport
{
  public:
    virtual ~Transport() = default;
    // Sends one request and returns the whole answer; "" when nothing answers.
    virtual std::string exchange(std::string_view request) = 0;
    // Sends bytes to a loopback port and closes (how the ELF loader takes a payload).
    virtual bool push(int port, std::string_view data) = 0;
    // True: calls finish inside ask() (the simulated WheelPad of the host snapshots).
    virtual bool synchronous() const
    {
        return false;
    }
};

std::unique_ptr<Transport> make_socket_transport();
// A WheelPad that lives in the app, on the real control-service code and an
// in-memory folder, with a wheel that moves on its own: for host snapshots and tests.
std::unique_ptr<Transport> make_demo_transport();

// ---- link ---------------------------------------------------------------------

enum class LinkState : unsigned char
{
    checking,
    online,
    offline,
};

enum class StartState : unsigned char
{
    idle,
    stopping, // asked the running WheelPad to stop, for a restart
    sending,  // the ELF goes to the loader
    waiting,  // sent; waiting for WheelPad to answer
    failed,   // start_error() says why
};

class Link
{
  public:
    explicit Link(std::unique_ptr<Transport> transport);
    ~Link();
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;

    // Reads finished requests and asks for the status now and then. Every
    // screen calls it each frame; twice in a frame is harmless.
    void update(float dt);
    void refresh();

    LinkState state() const
    {
        return state_;
    }
    bool online() const
    {
        return state_ == LinkState::online;
    }
    const Status &status() const
    {
        return status_;
    }
    const std::vector<PresetEntry> &presets() const
    {
        return presets_;
    }
    // Counts up whenever a new preset list arrived.
    unsigned presets_serial() const
    {
        return presets_serial_;
    }
    const Input &input() const
    {
        return input_;
    }
    // A screen that shows the live wheel calls this every frame.
    void want_input()
    {
        input_wanted_ = 2;
    }

    // Queues a request ("GET mariokart", "PUT name\n<text>", ...). The answer
    // comes through answered() with the ticket; the status and the preset
    // list are refreshed after every change.
    unsigned ask(std::string request);
    // True once, in the frame the answer is there.
    bool answered(unsigned ticket, Reply *reply);

    // The WheelPad this app carries.
    static const char *bundled_version();
    bool can_start() const;
    // Sends the app's WheelPad to the ELF loader (a running one hands over to it).
    void start();
    // Stops the running WheelPad, then starts the app's.
    void restart();
    void stop();
    bool starting() const
    {
        return start_ == StartState::stopping || start_ == StartState::sending ||
               start_ == StartState::waiting;
    }
    StartState start_state() const
    {
        return start_;
    }
    const std::string &start_error() const
    {
        return start_error_;
    }

  private:
    enum class Kind : unsigned char
    {
        status,
        list,
        input,
        request,
        push,
    };
    struct Job
    {
        unsigned ticket;
        Kind kind;
        std::string text;
    };

    static void *thread_main(void *self);
    void run();
    unsigned queue(Kind kind, std::string text);
    void finish(const Job &job, std::string raw, bool pushed);
    void took_status(const Reply &reply);
    // Reads the answers that arrived.
    void collect();

    std::unique_ptr<Transport> transport_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::map<unsigned, Reply> done_;
    std::map<unsigned, Kind> kinds_;
    unsigned next_ticket_ = 1;
    bool stopping_ = false;
    bool started_ = false;
    pthread_t thread_{};

    LinkState state_ = LinkState::checking;
    Status status_;
    std::vector<PresetEntry> presets_;
    unsigned presets_serial_ = 0;
    Input input_;
    int input_wanted_ = 0;
    unsigned status_ticket_ = 0, list_ticket_ = 0, input_ticket_ = 0, push_ticket_ = 0,
             stop_ticket_ = 0;
    std::vector<unsigned> mine_; // asked by screens; a change among them refreshes the list
    float since_status_ = 0.0f;
    bool want_list_ = true;
    StartState start_ = StartState::idle;
    float start_clock_ = 0.0f;
    std::string start_error_;
};

// Where the app's files are (/app0/assets on the console).
void set_assets(std::string assets);
// The app's one link; the first call makes it, on the socket transport.
Link &link();
// Replaces the link with one on this transport (host snapshots, tests).
void use_transport(std::unique_ptr<Transport> transport);

} // namespace hui::wheelpad

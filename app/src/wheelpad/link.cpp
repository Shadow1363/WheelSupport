// WheelPad app - Talking to WheelPad's control service without blocking a frame.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "wheelpad/link.hpp"

#include "core/save_file.hpp"
#include "wheelpad/shared.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

namespace hui::wheelpad
{

namespace
{

constexpr int kTimeoutMs = 1500;
constexpr std::size_t kMaxReply = 64u << 10;
constexpr std::size_t kMaxPayload = 4u << 20;
constexpr float kAskOnline = 1.0f;   // seconds between status checks while WheelPad answers
constexpr float kAskOffline = 3.0f;  // ... and while it does not
constexpr float kAskStarting = 0.5f; // ... and while it is being started
constexpr float kStartWait = 12.0f;  // seconds a started WheelPad gets to answer

#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

// Calls one(key, value) for every "key=value" line.
template <typename F> void each_pair(std::string_view body, F one)
{
    while (!body.empty())
    {
        const std::size_t end = body.find('\n');
        const std::string_view line = body.substr(0, end);
        body = end == std::string_view::npos ? std::string_view() : body.substr(end + 1);
        const std::size_t eq = line.find('=');
        if (eq != std::string_view::npos)
            one(line.substr(0, eq), line.substr(eq + 1));
    }
}

int to_int(std::string_view text, int base = 10)
{
    const std::string copy(text);
    return static_cast<int>(std::strtol(copy.c_str(), nullptr, base));
}

std::uint32_t to_hex(std::string_view text)
{
    const std::string copy(text);
    return static_cast<std::uint32_t>(std::strtoul(copy.c_str(), nullptr, 16));
}

class SocketTransport final : public Transport
{
  public:
    std::string exchange(std::string_view request) override
    {
        const int fd = open_loopback(kPort);
        if (fd < 0)
            return {};
        std::string answer;
        if (send_all(fd, request))
        {
            // WheelPad reads the request to its end, then answers and closes.
            shutdown(fd, SHUT_WR);
            char buffer[4096];
            for (;;)
            {
                const ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
                if (n <= 0 || answer.size() + static_cast<std::size_t>(n) > kMaxReply)
                    break;
                answer.append(buffer, static_cast<std::size_t>(n));
            }
        }
        close(fd);
        return answer;
    }

    bool push(int port, std::string_view data) override
    {
        const int fd = open_loopback(port);
        if (fd < 0)
            return false;
        const bool ok = send_all(fd, data);
        close(fd);
        return ok;
    }

  private:
    static int open_loopback(int port)
    {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
            return -1;
        timeval timeout{};
        timeout.tv_sec = kTimeoutMs / 1000;
        timeout.tv_usec = (kTimeoutMs % 1000) * 1000;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
#ifdef SO_NOSIGPIPE
        const int on = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<std::uint16_t>(port));
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0)
        {
            close(fd);
            return -1;
        }
        return fd;
    }

    static bool send_all(int fd, std::string_view data)
    {
        std::size_t sent = 0;
        while (sent < data.size())
        {
            const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, kSendFlags);
            if (n <= 0)
                return false;
            sent += static_cast<std::size_t>(n);
        }
        return true;
    }
};

std::string &assets_path()
{
    static std::string path = "/app0/assets";
    return path;
}

std::unique_ptr<Link> &instance()
{
    static std::unique_ptr<Link> link;
    return link;
}

// A request that changes files: the preset list is asked for again after it.
bool changes_files(std::string_view request)
{
    for (const char *verb : {"PUT ", "DELETE ", "RENAME ", "ASSIGN ", "SET "})
    {
        if (request.substr(0, std::strlen(verb)) == verb)
            return true;
    }
    return false;
}

} // namespace

// ---- replies ------------------------------------------------------------------

Reply parse_reply(std::string_view raw)
{
    Reply reply;
    if (raw.empty())
        return reply;
    reply.answered = true;
    const std::size_t end = raw.find('\n');
    const std::string_view first = raw.substr(0, end);
    reply.body = end == std::string_view::npos ? std::string() : std::string(raw.substr(end + 1));
    if (first == "OK")
        reply.ok = true;
    else if (first.substr(0, 3) == "ERR")
        reply.error = std::string(first.size() > 4 ? first.substr(4) : std::string_view("refused"));
    else
        reply.error = "an answer this app does not understand";
    return reply;
}

bool parse_status(std::string_view body, Status *status)
{
    Status next;
    bool any = false;
    each_pair(body,
              [&](std::string_view key, std::string_view value)
              {
                  any = true;
                  if (key == "version")
                      next.version = value;
                  else if (key == "wheel")
                      next.wheel = value == "1";
                  else if (key == "title")
                      next.title = value;
                  else if (key == "preset")
                      next.preset = value;
                  else if (key == "mode")
                      next.mode = value;
                  else if (key == "rate")
                      next.rate = to_int(value);
              });
    if (any)
        *status = std::move(next);
    return any;
}

bool parse_input(std::string_view body, Input *input)
{
    Input next;
    bool any = false;
    each_pair(body,
              [&](std::string_view key, std::string_view value)
              {
                  any = true;
                  if (key == "wheel")
                      next.wheel = value == "1";
                  else if (key == "steer")
                      next.steer = to_int(value);
                  else if (key == "rate")
                      next.rate = to_int(value);
                  else if (key == "gas")
                      next.gas = to_int(value);
                  else if (key == "brake")
                      next.brake = to_int(value);
                  else if (key == "clutch")
                      next.clutch = to_int(value);
                  else if (key == "held")
                      next.held = to_hex(value);
                  else if (key == "buttons")
                      next.buttons = to_hex(value);
                  else if (key == "lx")
                      next.lx = to_int(value);
                  else if (key == "ly")
                      next.ly = to_int(value);
                  else if (key == "rx")
                      next.rx = to_int(value);
                  else if (key == "ry")
                      next.ry = to_int(value);
                  else if (key == "l2")
                      next.l2 = to_int(value);
                  else if (key == "r2")
                      next.r2 = to_int(value);
              });
    if (any)
        *input = next;
    return any;
}

std::vector<PresetEntry> parse_list(std::string_view body)
{
    std::vector<PresetEntry> list;
    while (!body.empty())
    {
        const std::size_t end = body.find('\n');
        const std::string_view line = body.substr(0, end);
        body = end == std::string_view::npos ? std::string_view() : body.substr(end + 1);
        const std::size_t tab = line.find('\t');
        PresetEntry entry;
        entry.name = line.substr(0, tab);
        if (entry.name.empty())
            continue;
        std::string_view titles =
            tab == std::string_view::npos ? std::string_view() : line.substr(tab + 1);
        while (!titles.empty())
        {
            const std::size_t comma = titles.find(',');
            if (comma != 0)
                entry.titles.emplace_back(titles.substr(0, comma));
            titles = comma == std::string_view::npos ? std::string_view() : titles.substr(comma + 1);
        }
        list.push_back(std::move(entry));
    }
    return list;
}

int compare_versions(std::string_view a, std::string_view b)
{
    while (!a.empty() || !b.empty())
    {
        const auto part = [](std::string_view &text)
        {
            const std::size_t dot = text.find('.');
            const int value = text.empty() ? -1 : to_int(text.substr(0, dot));
            text = dot == std::string_view::npos ? std::string_view() : text.substr(dot + 1);
            return value;
        };
        const int x = part(a);
        const int y = part(b);
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

std::unique_ptr<Transport> make_socket_transport()
{
    return std::make_unique<SocketTransport>();
}

// ---- link ---------------------------------------------------------------------

Link::Link(std::unique_ptr<Transport> transport) : transport_(std::move(transport))
{
    // Never name threads: pthread_setname_np hangs on the console.
    if (!transport_->synchronous())
        started_ = pthread_create(&thread_, nullptr, &Link::thread_main, this) == 0;
    since_status_ = 1e9f; // ask at once
}

Link::~Link()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (started_)
        pthread_join(thread_, nullptr);
}

void *Link::thread_main(void *self)
{
    static_cast<Link *>(self)->run();
    return nullptr;
}

void Link::run()
{
    for (;;)
    {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (stopping_)
                return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        if (job.kind == Kind::push)
            finish(job, {}, transport_->push(kLoaderPort, job.text));
        else
            finish(job, transport_->exchange(job.text), false);
    }
}

unsigned Link::queue(Kind kind, std::string text)
{
    unsigned ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ticket = next_ticket_++;
        kinds_[ticket] = kind;
        if (!transport_->synchronous())
            jobs_.push_back({ticket, kind, std::move(text)});
    }
    if (transport_->synchronous())
    {
        const Job job{ticket, kind, std::move(text)};
        if (kind == Kind::push)
            finish(job, {}, transport_->push(kLoaderPort, job.text));
        else
            finish(job, transport_->exchange(job.text), false);
    }
    else
    {
        wake_.notify_one();
    }
    return ticket;
}

void Link::finish(const Job &job, std::string raw, bool pushed)
{
    Reply reply;
    if (job.kind == Kind::push)
    {
        reply.answered = pushed;
        reply.ok = pushed;
        if (!pushed)
            reply.error = "Nothing took it on port 9021: is etaHEN's ELF loader on?";
    }
    else
    {
        reply = parse_reply(raw);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    done_[job.ticket] = std::move(reply);
}

bool Link::answered(unsigned ticket, Reply *reply)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = done_.find(ticket);
    if (ticket == 0 || found == done_.end())
        return false;
    *reply = std::move(found->second);
    done_.erase(found);
    kinds_.erase(ticket);
    return true;
}

unsigned Link::ask(std::string request)
{
    const bool changes = changes_files(request);
    const unsigned ticket = queue(Kind::request, std::move(request));
    if (changes)
        mine_.push_back(ticket);
    return ticket;
}

void Link::refresh()
{
    since_status_ = 1e9f;
    want_list_ = true;
}

void Link::took_status(const Reply &reply)
{
    if (!reply.answered)
    {
        state_ = LinkState::offline;
        return;
    }
    if (state_ != LinkState::online)
        want_list_ = true;
    state_ = LinkState::online;
    if (reply.ok)
        parse_status(reply.body, &status_);
    if (start_ == StartState::waiting && compare_versions(status_.version, bundled_version()) == 0)
        start_ = StartState::idle;
}

void Link::update(float dt)
{
    since_status_ += dt;
    start_clock_ += dt;
    if (input_wanted_ > 0)
        --input_wanted_;
    collect();

    const float every = starting() ? kAskStarting : online() ? kAskOnline : kAskOffline;
    if (status_ticket_ == 0 && since_status_ >= every)
    {
        since_status_ = 0.0f;
        status_ticket_ = queue(Kind::status, "STATUS");
    }
    collect(); // a synchronous transport has answered already
    if (online() && want_list_ && list_ticket_ == 0)
    {
        want_list_ = false;
        list_ticket_ = queue(Kind::list, "LIST");
    }
    if (online() && input_wanted_ > 0 && input_ticket_ == 0)
        input_ticket_ = queue(Kind::input, "INPUT");
    collect();
}

void Link::collect()
{
    Reply reply;
    if (status_ticket_ != 0 && answered(status_ticket_, &reply))
    {
        status_ticket_ = 0;
        took_status(reply);
    }
    if (list_ticket_ != 0 && answered(list_ticket_, &reply))
    {
        list_ticket_ = 0;
        if (reply.ok)
        {
            presets_ = parse_list(reply.body);
            ++presets_serial_;
        }
    }
    if (input_ticket_ != 0 && answered(input_ticket_, &reply))
    {
        input_ticket_ = 0;
        if (reply.ok)
            parse_input(reply.body, &input_);
    }
    if (stop_ticket_ != 0 && answered(stop_ticket_, &reply))
    {
        stop_ticket_ = 0;
        since_status_ = kAskOnline - 0.4f; // it closes within half a second
    }
    if (push_ticket_ != 0 && answered(push_ticket_, &reply))
    {
        push_ticket_ = 0;
        if (reply.ok)
        {
            start_ = StartState::waiting;
            start_clock_ = 0.0f;
        }
        else
        {
            start_ = StartState::failed;
            start_error_ = reply.error;
        }
    }
    // A change a screen asked for answered: the list (and the preset in use) may differ now.
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = mine_.begin(); it != mine_.end();)
        {
            if (done_.count(*it) != 0 || kinds_.count(*it) == 0)
            {
                want_list_ = true;
                since_status_ = 1e9f;
                it = mine_.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
    if (start_ == StartState::waiting && start_clock_ > kStartWait)
    {
        start_ = StartState::failed;
        start_error_ = online() ? "Another WheelPad still answers: it did not hand over"
                                : "WheelPad was sent but does not answer";
    }

}

const char *Link::bundled_version()
{
    return WHEELPAD_VERSION;
}

bool Link::can_start() const
{
    static const bool present = [] {
        std::string data;
        return save::read_file(assets_path() + "/wheelpad.elf", &data, kMaxPayload) &&
               data.size() > 4 && data.compare(0, 4, "\x7f" "ELF") == 0;
    }();
    return present || transport_->synchronous();
}

void Link::start()
{
    if (starting())
        return;
    std::string data;
    if (transport_->synchronous())
        data = "\x7f" "ELF (simulated)";
    else if (!save::read_file(assets_path() + "/wheelpad.elf", &data, kMaxPayload))
    {
        start_ = StartState::failed;
        start_error_ = "This app has no wheelpad.elf in its assets";
        return;
    }
    start_ = StartState::sending;
    start_error_.clear();
    start_clock_ = 0.0f;
    push_ticket_ = queue(Kind::push, std::move(data));
}

void Link::restart()
{
    // A new WheelPad stops the one that runs and takes over (its pid file says
    // which), so a restart is a start.
    start();
}

void Link::stop()
{
    if (stop_ticket_ == 0)
        stop_ticket_ = queue(Kind::request, "STOP");
}

void set_assets(std::string assets)
{
    assets_path() = std::move(assets);
}

void use_transport(std::unique_ptr<Transport> transport)
{
    instance() = std::make_unique<Link>(std::move(transport));
}

Link &link()
{
    if (!instance())
        instance() = std::make_unique<Link>(make_socket_transport());
    return *instance();
}

} // namespace hui::wheelpad

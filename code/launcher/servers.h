#pragma once
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace servers {
enum class Game { Q3A, QL };
struct Endpoint {
    std::string ip;
    unsigned port;
};
struct Player {
    std::string name;
    int score;
    std::optional<int> ping;
};
struct Snapshot {
    Game game;
    Endpoint query;
    std::optional<unsigned> gamePort;
    std::string name, map, mod, mode;
    std::optional<int> protocol, occupied, capacity, bots, ping;
    std::optional<bool> locked;
    std::optional<std::vector<Player>> players;
    std::map<std::string,std::string> rules;
    std::vector<std::string> warnings;
    std::optional<int> humans() const;
    bool canNotify(int threshold) const;
};
struct Filter {
    bool ignoreBots=false, hideEmpty=false, hideFull=false, hideBotsOnly=false, hideLocked=false;
    std::optional<int> count(const Snapshot&) const;
    bool accepts(const Snapshot&) const;
};
// Blocking calls for a worker thread. Numeric IPv4 only. Timeout per exchange.
Snapshot query(Game, const Endpoint&, bool details, std::chrono::milliseconds timeout);
std::vector<Endpoint> discover(Game, const Endpoint& master, int protocol,
                               std::chrono::milliseconds timeout);

struct Target {
    Game game;
    Endpoint endpoint;
    bool details=false;
};
struct Directory {
    std::vector<Target> targets;
    std::vector<std::string> warnings;
    bool fromQuakeHub=false;
};
Directory directory(Game);
Endpoint parseEndpoint(const std::string& address);
// User-entered host[:port]. May block on DNS, unlike parseEndpoint.
Endpoint resolveDirect(const std::string& address);
std::vector<Endpoint> quakeList(const std::string& html);
std::vector<std::string> connectArguments(const Snapshot&);
Snapshot identify(const Endpoint&,std::chrono::milliseconds timeout);
struct Update {
    Target target;
    std::optional<Snapshot> snapshot;
    std::string error;
};
enum class Event { Active, SlotAvailable };
struct Watch {
    std::optional<int> threshold;
    bool slot=false;
    std::optional<bool> wasFull;
    bool armed=false;
    unsigned below=0;
    bool subscribe(const Snapshot&,int minimum);
    std::vector<Event> observe(const Snapshot&);
};
struct Entry {
    std::chrono::steady_clock::time_point rosterTime{};
    bool cachedRoster=false;
    std::optional<Snapshot> last;
    std::chrono::steady_clock::time_point received{};
    std::string error;
    Watch watch;
    std::vector<Event> apply(Update);
};
// Submit selected/pinned servers first. A new refresh supersedes the old batch.
class Browser {
    struct State;
    std::unique_ptr<State> state;
public:
    explicit Browser(unsigned workers=6);
    ~Browser();
    void refresh(std::vector<Target> targets, std::chrono::milliseconds timeout,
                 std::chrono::milliseconds repeatAfter={},bool retry=false);
    std::vector<Update> drain();
};
}

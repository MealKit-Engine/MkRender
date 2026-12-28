#pragma once

#include "SceneEdit.h"

#include <mkcontract/CoeditNet.h>
#include <mkcontract/CoeditSession.h>

#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <string>

// A co-edit session of this window (docs: notes/REALTIME_COEDIT_DESIGN, MealKit-Contract "Co-edit session"): the host runs the ordering
// server and a listener and takes part itself; a joiner connects to a host. poll() once a frame does all the network work
// and hands the server's ops to the edit API. A joiner whose connection breaks keeps editing and connects again every second:
// the server gives it the ops it missed and the changes it made meanwhile are sent again.
namespace mkrender::tool {

class CoeditLink {
public:
    enum class Mode { Off, Host, Join };

    // The host's scene text is the session's start. lan: other computers may join (needs a token: made here when `token` is empty).
    // painted: the painted files as this window has them, asked when the session first touches one (mkcontract/CoeditPaint.h)
    bool host(const std::string& sceneText, const std::string& hash, uint16_t port, bool lan, std::string token,
              mkcontract::coedit::PaintedFiles::BaseReader painted, std::string& error);
    // Connects, says hello and waits for the scene (up to a few seconds). sceneText: the host's scene as of now
    bool join(const std::string& address, const std::string& hash, const std::string& token, std::string& error, std::string& sceneText);
    // After the scene is in place (and edit.reset() was called): ops flow both ways
    void attach(SceneEdit& edit);
    void stop();

    // Network and the server's ops for the editor; call once a frame
    void poll();
    // Test aid: breaks the connection of a joiner as a network failure would (it then comes back by itself)
    void dropConnection();

    Mode mode() const { return m_mode; }
    bool active() const { return m_mode != Mode::Off; }
    bool joined() const { return m_mode == Mode::Join; } // in somebody else's session
    bool lan() const { return m_lan; }
    bool reconnecting() const { return m_mode == Mode::Join && !m_link.open(); }
    uint16_t port() const { return m_port; }
    const std::string& token() const { return m_token; }
    size_t participants() const;
    // Where this editor is (the selected ids, "3,7"): sent when it changes, and now and then so that late joiners see it
    void setPresence(const std::string& text);
    struct Remote {
        std::string name, text;
    };
    const std::map<uint32_t, Remote>& others() const { return m_others; }
    uint32_t me() const { return m_me; }
    // Short messages for the user (a lost line, a dropped connection), oldest first
    std::string takeNotice();

private:
    void sendLine(const std::string& line);
    void route(const std::vector<mkcontract::coedit::Server::Out>& out);
    void handle(const mkcontract::coedit::ServerEvent& ev);
    void pushLine(const std::string& line);
    void tryReconnect();
    void resendUnconfirmed();
    void leave(const std::string& why);

    using Clock = std::chrono::steady_clock;
    Mode m_mode = Mode::Off;
    SceneEdit* m_edit = nullptr;
    uint16_t m_port = 0;
    bool m_lan = false;
    std::string m_token, m_hash, m_address, m_clientId;
    uint32_t m_me = 0;
    uint32_t m_peers = 1;
    uint64_t m_lastSeq = 0;
    mkcontract::coedit::IdPool m_ids;
    std::deque<mkcontract::coedit::ServerEvent> m_events;
    std::deque<std::string> m_notices;
    std::map<uint32_t, Remote> m_others; // the other editors and what they have selected
    std::string m_presence;
    Clock::time_point m_presenceSent{};
    // host
    std::unique_ptr<mkcontract::coedit::Server> m_server;
    mkcontract::coedit::net::Host m_host;
    // join
    mkcontract::coedit::net::Connection m_link;
    Clock::time_point m_lastHeard, m_lastPing, m_nextTry, m_lostAt;
    bool m_silentNotice = false;
    bool m_resuming = false;
    bool m_lost = false;
};

} // namespace mkrender::tool

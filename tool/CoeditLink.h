#pragma once

#include "SceneEdit.h"

#include <mkcontract/CoeditNet.h>
#include <mkcontract/CoeditSession.h>

#include <deque>
#include <map>
#include <memory>
#include <string>

// A co-edit session of this window (docs: notes/REALTIME_COEDIT_DESIGN, MealKit-Contract "Co-edit session"): the host runs the ordering
// server and a listener on 127.0.0.1 and takes part itself; a joiner connects to a host. poll() once a frame does all the network work
// and hands the server's ops to the edit API.
namespace mkrender::tool {

class CoeditLink {
public:
    enum class Mode { Off, Host, Join };

    // The host's scene text is the session's start. false: error says why (port taken...)
    bool host(const std::string& sceneText, const std::string& hash, uint16_t port, std::string& error);
    // Connects, says hello and waits for the scene (up to a few seconds). sceneText: the host's scene as of now
    bool join(const std::string& address, const std::string& hash, std::string& error, std::string& sceneText);
    // After the scene is in place (and edit.reset() was called): ops flow both ways
    void attach(SceneEdit& edit);
    void stop();

    // Network and the server's ops for the editor; call once a frame
    void poll();

    Mode mode() const { return m_mode; }
    bool active() const { return m_mode != Mode::Off; }
    uint16_t port() const { return m_port; }
    size_t participants() const;
    // Short messages for the user (a lost line, a dropped connection), oldest first
    std::string takeNotice();

private:
    void sendLine(const std::string& line);
    void route(const std::vector<mkcontract::coedit::Server::Out>& out);
    void handle(const mkcontract::coedit::ServerEvent& ev);
    void pushLine(const std::string& line);

    Mode m_mode = Mode::Off;
    SceneEdit* m_edit = nullptr;
    uint16_t m_port = 0;
    uint32_t m_me = 0;
    uint32_t m_peers = 1;
    mkcontract::coedit::IdPool m_ids;
    std::deque<mkcontract::coedit::ServerEvent> m_events;
    std::deque<std::string> m_notices;
    // host
    std::unique_ptr<mkcontract::coedit::Server> m_server;
    mkcontract::coedit::net::Listener m_listener;
    std::map<uint32_t, mkcontract::coedit::net::Connection> m_remote;
    uint32_t m_nextPeer = 1;
    // join
    mkcontract::coedit::net::Connection m_link;
};

} // namespace mkrender::tool

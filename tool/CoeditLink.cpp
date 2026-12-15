#include "CoeditLink.h"

#include <chrono>
#include <thread>

namespace mkrender::tool {

using namespace mkcontract::coedit;

bool CoeditLink::host(const std::string& sceneText, const std::string& hash, uint16_t port, std::string& error) {
    stop();
    auto server = std::make_unique<Server>(sceneText, hash);
    if (!server->valid()) {
        error = server->error();
        return false;
    }
    if (!m_listener.listen(port, error)) return false;
    m_server = std::move(server);
    m_mode = Mode::Host;
    m_port = m_listener.port();
    m_me = 0;
    m_nextPeer = 1;
    route(m_server->receive(0, helloLine(hash, "host"))); // the host takes part as peer 0
    return true;
}

bool CoeditLink::join(const std::string& address, const std::string& hash, std::string& error, std::string& sceneText) {
    stop();
    const size_t colon = address.rfind(':');
    const int port = colon == std::string::npos ? 0 : std::atoi(address.c_str() + colon + 1);
    if (port <= 0 || port > 65535) {
        error = "Use host:port, like 127.0.0.1:7777";
        return false;
    }
    if (!m_link.connect(address.substr(0, colon), static_cast<uint16_t>(port), 3000, error)) return false;
    m_link.send(helloLine(hash, "peer"));
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(10)) {
        for (const std::string& line : m_link.poll()) {
            ServerEvent ev;
            std::string why;
            if (!parseServerLine(line, ev, why)) continue;
            if (ev.kind == ServerEvent::Kind::Reject) {
                error = ev.text;
                m_link.close();
                return false;
            }
            if (ev.kind == ServerEvent::Kind::Welcome) {
                sceneText = ev.text;
                m_me = ev.peer;
                m_peers = ev.peers;
                m_ids.add(ev.idStart, ev.idCount);
                m_mode = Mode::Join;
                m_port = static_cast<uint16_t>(port);
                return true; // lines that came after it are read by poll()
            }
        }
        if (!m_link.open()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    error = "No answer from " + address;
    m_link.close();
    return false;
}

void CoeditLink::attach(SceneEdit& edit) {
    m_edit = &edit;
    edit.setSession(true);
    edit.onLocalOp = [this](uint32_t cseq, const Op& op) { sendLine(opLine(cseq, op)); };
    edit.allocateId = [this]() -> uint32_t {
        const uint32_t id = m_ids.take();
        if (m_ids.left() < 100) sendLine(idsLine());
        return id;
    };
    edit.onConflict = [this](const std::string& text) { m_notices.push_back(text); };
}

void CoeditLink::stop() {
    if (m_edit) {
        m_edit->setSession(false);
        m_edit->onLocalOp = nullptr;
        m_edit->allocateId = nullptr;
        m_edit->onConflict = nullptr;
        m_edit = nullptr;
    }
    m_link.close();
    m_remote.clear();
    m_listener.close();
    m_server.reset();
    m_events.clear();
    m_ids.clear();
    m_mode = Mode::Off;
    m_port = 0;
    m_peers = 1;
}

size_t CoeditLink::participants() const { return m_mode == Mode::Host && m_server ? m_server->participants() : m_peers; }

std::string CoeditLink::takeNotice() {
    if (m_notices.empty()) return {};
    std::string text = std::move(m_notices.front());
    m_notices.pop_front();
    return text;
}

void CoeditLink::pushLine(const std::string& line) {
    ServerEvent ev;
    std::string why;
    if (parseServerLine(line, ev, why)) m_events.push_back(std::move(ev));
}

void CoeditLink::route(const std::vector<Server::Out>& out) {
    for (const Server::Out& o : out) {
        if (o.peer == 0) pushLine(o.line);
        else if (const auto it = m_remote.find(o.peer); it != m_remote.end()) it->second.send(o.line);
    }
}

void CoeditLink::sendLine(const std::string& line) {
    if (m_mode == Mode::Host && m_server) route(m_server->receive(0, line));
    else if (m_mode == Mode::Join) m_link.send(line);
}

void CoeditLink::handle(const ServerEvent& ev) {
    switch (ev.kind) {
    case ServerEvent::Kind::Welcome:
        m_me = ev.peer;
        m_peers = ev.peers;
        m_ids.add(ev.idStart, ev.idCount);
        break;
    case ServerEvent::Kind::Ids: m_ids.add(ev.idStart, ev.idCount); break;
    case ServerEvent::Kind::Peers: m_peers = ev.peers; break;
    case ServerEvent::Kind::Reject: m_notices.push_back(ev.text); break;
    case ServerEvent::Kind::Op:
        if (m_edit) m_edit->remoteOp(ev.op, ev.peer == m_me, ev.cseq, ev.ok);
        break;
    }
}

void CoeditLink::poll() {
    if (m_mode == Mode::Host && m_server) {
        for (net::Connection& c : m_listener.accept()) m_remote[m_nextPeer++] = std::move(c);
        for (auto it = m_remote.begin(); it != m_remote.end();) {
            const uint32_t peer = it->first;
            std::vector<std::string> lines = it->second.poll();
            const bool open = it->second.open();
            for (const std::string& line : lines) route(m_server->receive(peer, line));
            if (!open) {
                it = m_remote.erase(it);
                route(m_server->disconnect(peer));
            } else {
                ++it;
            }
        }
        m_peers = static_cast<uint32_t>(m_server->participants());
    } else if (m_mode == Mode::Join) {
        for (const std::string& line : m_link.poll()) pushLine(line);
        if (!m_link.open()) {
            m_notices.push_back("The session ended: the connection is closed");
            m_events.clear();
            if (m_edit) m_edit->setSession(false);
            stop();
            return;
        }
    }
    while (!m_events.empty()) {
        const ServerEvent ev = std::move(m_events.front());
        m_events.pop_front();
        handle(ev);
    }
}

} // namespace mkrender::tool

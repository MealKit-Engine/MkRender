#include "CoeditLink.h"

#include <random>
#include <thread>

namespace mkrender::tool {

using namespace mkcontract::coedit;

namespace {
std::string randomText(size_t digits) {
    static std::random_device device;
    std::string text;
    for (size_t i = 0; i < digits; ++i) text += "0123456789abcdef"[device() % 16];
    return text;
}
constexpr auto kReconnectGiveUp = std::chrono::seconds(120);
constexpr auto kSilence = std::chrono::seconds(3); // no word from the host while changes wait for their answer
} // namespace

bool CoeditLink::host(const std::string& sceneText, const std::string& hash, uint16_t port, bool lan, std::string token, std::string& error) {
    stop();
    if (lan && token.empty()) token = randomText(6);
    auto server = std::make_unique<Server>(sceneText, hash, 1000, token);
    if (!server->valid()) {
        error = server->error();
        return false;
    }
    if (!m_listener.listen(port, error, lan)) return false;
    m_server = std::move(server);
    m_mode = Mode::Host;
    m_port = m_listener.port();
    m_lan = lan;
    m_token = token;
    m_hash = hash;
    m_nextPeer = 1;
    route(m_server->receive(0, helloLine(hash, "Host", token, "host"))); // the host takes part as transport peer 0
    return true;
}

bool CoeditLink::join(const std::string& address, const std::string& hash, const std::string& token, std::string& error, std::string& sceneText) {
    stop();
    const size_t colon = address.rfind(':');
    const int port = colon == std::string::npos ? 0 : std::atoi(address.c_str() + colon + 1);
    if (port <= 0 || port > 65535) {
        error = "Use host:port, like 127.0.0.1:7777";
        return false;
    }
    if (!m_link.connect(address.substr(0, colon), static_cast<uint16_t>(port), 3000, error)) {
        error += " (is the host running, and is its firewall open for this port?)";
        return false;
    }
    m_clientId = randomText(16);
    m_link.send(helloLine(hash, "Editor " + m_clientId.substr(0, 4), token, m_clientId));
    const auto start = Clock::now();
    while (Clock::now() - start < std::chrono::seconds(10)) {
        const std::vector<std::string> batch = m_link.poll();
        for (size_t at = 0; at < batch.size(); ++at) {
            const std::string& line = batch[at];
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
                m_lastSeq = ev.seq;
                m_ids.add(ev.idStart, ev.idCount);
                m_mode = Mode::Join;
                m_port = static_cast<uint16_t>(port);
                m_address = address;
                m_token = token;
                m_hash = hash;
                m_lastHeard = m_lastPing = Clock::now();
                m_events.clear();
                for (size_t k = at + 1; k < batch.size(); ++k) { // what came in the same read (the brush strokes so far, who is where)
                    ServerEvent later;
                    if (parseServerLine(batch[k], later, why)) m_events.push_back(std::move(later));
                }
                return true; // lines that come after are read by poll()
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
    if (m_mode == Mode::Join && m_link.open()) m_link.send(byeLine());
    m_link.close();
    m_remote.clear();
    m_listener.close();
    m_server.reset();
    m_events.clear();
    m_ids.clear();
    m_mode = Mode::Off;
    m_port = 0;
    m_peers = 1;
    m_lan = false;
    m_lost = m_resuming = m_silentNotice = false;
    m_others.clear();
    m_presence.clear();
    m_token.clear();
}

void CoeditLink::leave(const std::string& why) {
    m_notices.push_back(why);
    std::deque<std::string> keep = std::move(m_notices); // stop() does not touch the notices, but the caller may read them after
    stop();
    m_notices = std::move(keep);
}

size_t CoeditLink::participants() const { return m_mode == Mode::Host && m_server ? m_server->participants() : m_peers; }

std::string CoeditLink::takeNotice() {
    if (m_notices.empty()) return {};
    std::string text = std::move(m_notices.front());
    m_notices.pop_front();
    return text;
}

void CoeditLink::setPresence(const std::string& text) {
    if (m_mode == Mode::Off || (m_mode == Mode::Join && !m_link.open())) return;
    const auto now = Clock::now();
    if (text == m_presence && now - m_presenceSent < std::chrono::seconds(3)) return;
    m_presence = text;
    m_presenceSent = now;
    sendLine(presenceLine(text));
}

void CoeditLink::dropConnection() {
    if (m_mode == Mode::Join) m_link.close();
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
    else if (m_mode == Mode::Join && !m_resuming) m_link.send(line); // while coming back the changes wait in the edit API's list
}

void CoeditLink::resendUnconfirmed() {
    if (!m_edit) return;
    for (const auto& [cseq, op] : m_edit->unconfirmedWithNumbers()) m_link.send(opLine(cseq, op)); // the server ignores those it has
}

void CoeditLink::handle(const ServerEvent& ev) {
    switch (ev.kind) {
    case ServerEvent::Kind::Welcome:
        m_me = ev.peer;
        m_peers = ev.peers;
        m_lastSeq = ev.seq;
        m_ids.add(ev.idStart, ev.idCount);
        break;
    case ServerEvent::Kind::Resumed:
        m_peers = ev.peers;
        m_resuming = false;
        m_lost = false;
        m_notices.push_back("Connected again");
        resendUnconfirmed();
        break;
    case ServerEvent::Kind::Presence:
        if (ev.peer == m_me) break;
        if (ev.name.empty()) m_others.erase(ev.peer);
        else m_others[ev.peer] = {ev.name, ev.text};
        break;
    case ServerEvent::Kind::Table: break; // table files belong to the engine editor
    case ServerEvent::Kind::Ids: m_ids.add(ev.idStart, ev.idCount); break;
    case ServerEvent::Kind::Peers: m_peers = ev.peers; break;
    case ServerEvent::Kind::Reject: m_notices.push_back(ev.text); break;
    case ServerEvent::Kind::Asset: // the brush strokes of the session so far, after the welcome
        if (m_edit) m_edit->remoteOp(ev.op, false, 0, true);
        break;
    case ServerEvent::Kind::Op:
        m_lastSeq = ev.seq;
        if (m_edit) m_edit->remoteOp(ev.op, ev.peer == m_me, ev.cseq, ev.ok);
        break;
    }
}

void CoeditLink::tryReconnect() {
    const auto now = Clock::now();
    if (now - m_lostAt > kReconnectGiveUp) {
        leave("The session ended: the host did not answer for 2 minutes");
        return;
    }
    if (now < m_nextTry) return;
    m_nextTry = now + std::chrono::seconds(1);
    std::string error;
    if (!m_link.connect(m_address.substr(0, m_address.rfind(':')), m_port, 300, error)) return;
    m_resuming = true;
    m_link.send(helloLine(m_hash, "Editor " + m_clientId.substr(0, 4), m_token, m_clientId, static_cast<int64_t>(m_lastSeq)));
    m_lastHeard = now;
}

void CoeditLink::poll() {
    const auto now = Clock::now();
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
        if (m_link.open()) {
            const std::vector<std::string> lines = m_link.poll();
            for (const std::string& line : lines) pushLine(line);
            if (!lines.empty()) {
                m_lastHeard = now;
                m_silentNotice = false;
            }
            if (!m_link.open() && !m_lost) { // closed during the read
                m_lost = true;
                m_lostAt = m_nextTry = now;
                m_resuming = false;
                m_notices.push_back("The connection to the host is lost: connecting again");
            } else if (!m_resuming && now - m_lastPing > std::chrono::seconds(1)) {
                m_lastPing = now;
                m_link.send(pingLine()); // the answer shows the line is alive
            }
            if (m_link.open() && m_edit && m_edit->unconfirmed() > 0 && !m_resuming && now - m_lastHeard > kSilence && !m_silentNotice) {
                m_silentNotice = true;
                m_notices.push_back("The host has not answered for 3 seconds");
            }
        }
        if (!m_link.open()) {
            if (!m_lost) {
                m_lost = true;
                m_lostAt = m_nextTry = now;
                m_notices.push_back("The connection to the host is lost: connecting again");
            }
            m_resuming = false;
            tryReconnect();
            if (m_mode == Mode::Off) return;
        }
    }
    while (!m_events.empty()) {
        const ServerEvent ev = std::move(m_events.front());
        m_events.pop_front();
        if (ev.kind == ServerEvent::Kind::Reject && m_mode == Mode::Join) {
            leave("The session ended: " + ev.text);
            return;
        }
        handle(ev);
    }
}

} // namespace mkrender::tool

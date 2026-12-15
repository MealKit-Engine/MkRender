#include "mkcontract/CoeditSession.h"

#include <algorithm>
#include <charconv>

namespace mkcontract::coedit {
namespace {

std::vector<std::string_view> parts(std::string_view line) {
    std::vector<std::string_view> out;
    size_t from = 0;
    for (;;) {
        const size_t at = line.find('\t', from);
        if (at == std::string_view::npos) {
            out.push_back(line.substr(from));
            return out;
        }
        out.push_back(line.substr(from, at - from));
        from = at + 1;
    }
}

template <class T>
bool number(std::string_view s, T& out) {
    if (s.empty()) return false;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc() && end == s.data() + s.size();
}

} // namespace

Server::Server(const std::string& sceneText, std::string hash, uint32_t idBlock) : m_hash(std::move(hash)), m_idBlock(idBlock ? idBlock : 1000) {
    m_valid = m_doc.parse(sceneText, m_error);
    for (uint32_t id : m_doc.ids()) m_nextIds = std::max(m_nextIds, id + 1);
}

void Server::broadcast(std::vector<Out>& out, const std::string& line) const {
    for (const auto& [peer, name] : m_joined) out.push_back({peer, line});
}

std::vector<Server::Out> Server::grant(uint32_t peer, const char* what) {
    const uint32_t start = m_nextIds;
    m_nextIds += m_idBlock;
    return {{peer, std::string(what) + "\t" + std::to_string(start) + "\t" + std::to_string(m_idBlock)}};
}

std::vector<Server::Out> Server::receive(uint32_t peer, std::string_view line) {
    std::vector<Out> out;
    const std::vector<std::string_view> p = parts(line);
    const bool in = m_joined.count(peer) != 0;
    if (p[0] == "hello") {
        if (in || !m_valid) return out;
        uint32_t proto = 0;
        std::string hash, name;
        if (p.size() < 4 || !number(p[1], proto) || !unescapeText(p[2], hash) || !unescapeText(p[3], name)) {
            out.push_back({peer, "reject\tbad hello"});
            return out;
        }
        if (proto != kProtocol) {
            out.push_back({peer, "reject\t" + escapeText("another co-edit protocol version")});
            return out;
        }
        if (hash != m_hash) {
            out.push_back({peer, "reject\t" + escapeText("another editor version or object kinds (" + hash + " | " + m_hash + ")")});
            return out;
        }
        m_joined[peer] = name;
        const uint32_t start = m_nextIds;
        m_nextIds += m_idBlock;
        out.push_back({peer, "welcome\t" + std::to_string(peer) + "\t" + std::to_string(m_seq) + "\t" + std::to_string(start) + "\t" +
                                 std::to_string(m_idBlock) + "\t" + std::to_string(m_joined.size()) + "\t" + escapeText(m_doc.text())});
        for (const auto& [other, otherName] : m_joined)
            if (other != peer) out.push_back({other, "peers\t" + std::to_string(m_joined.size())});
        return out;
    }
    if (!in) return out;
    if (p[0] == "op") {
        uint32_t cseq = 0;
        std::string text, error;
        Op op;
        if (p.size() < 3 || !number(p[1], cseq) || !unescapeText(p[2], text) || !parseOp(text, op, error)) return out; // not an op: ignored
        const bool ok = m_doc.apply(op);
        if (!ok) ++m_dropped;
        ++m_seq;
        broadcast(out, "op\t" + std::to_string(m_seq) + "\t" + std::to_string(peer) + "\t" + std::to_string(cseq) + "\t" + (ok ? "1" : "0") + "\t" + escapeText(text));
    } else if (p[0] == "ids") {
        return grant(peer, "ids");
    } else if (p[0] == "bye") {
        return disconnect(peer);
    }
    return out;
}

std::vector<Server::Out> Server::disconnect(uint32_t peer) {
    std::vector<Out> out;
    if (!m_joined.erase(peer)) return out;
    broadcast(out, "peers\t" + std::to_string(m_joined.size()));
    return out;
}

bool parseServerLine(std::string_view line, ServerEvent& out, std::string& error) {
    const std::vector<std::string_view> p = parts(line);
    ServerEvent e;
    const auto fail = [&](const char* why) {
        error = why;
        return false;
    };
    if (p[0] == "welcome") {
        e.kind = ServerEvent::Kind::Welcome;
        if (p.size() < 7 || !number(p[1], e.peer) || !number(p[2], e.seq) || !number(p[3], e.idStart) || !number(p[4], e.idCount) ||
            !number(p[5], e.peers) || !unescapeText(p[6], e.text))
            return fail("bad welcome");
    } else if (p[0] == "reject") {
        e.kind = ServerEvent::Kind::Reject;
        if (p.size() > 1) unescapeText(p[1], e.text);
    } else if (p[0] == "op") {
        e.kind = ServerEvent::Kind::Op;
        uint32_t ok = 0;
        std::string text;
        if (p.size() < 6 || !number(p[1], e.seq) || !number(p[2], e.peer) || !number(p[3], e.cseq) || !number(p[4], ok) || !unescapeText(p[5], text) ||
            !parseOp(text, e.op, error))
            return fail("bad op message");
        e.ok = ok != 0;
    } else if (p[0] == "ids") {
        e.kind = ServerEvent::Kind::Ids;
        if (p.size() < 3 || !number(p[1], e.idStart) || !number(p[2], e.idCount)) return fail("bad ids");
    } else if (p[0] == "peers") {
        e.kind = ServerEvent::Kind::Peers;
        if (p.size() < 2 || !number(p[1], e.peers)) return fail("bad peers");
    } else {
        return fail("unknown message");
    }
    out = std::move(e);
    return true;
}

std::string helloLine(const std::string& hash, const std::string& name) {
    return "hello\t" + std::to_string(kProtocol) + "\t" + escapeText(hash) + "\t" + escapeText(name);
}
std::string opLine(uint32_t cseq, const Op& op) { return "op\t" + std::to_string(cseq) + "\t" + escapeText(opText(op)); }
std::string idsLine() { return "ids"; }
std::string byeLine() { return "bye"; }

uint32_t IdPool::take() {
    while (!m_blocks.empty() && m_blocks.front().count == 0) m_blocks.pop_front();
    if (m_blocks.empty()) return 0;
    Block& b = m_blocks.front();
    --b.count;
    return b.next++;
}

uint32_t IdPool::left() const {
    uint32_t n = 0;
    for (const Block& b : m_blocks) n += b.count;
    return n;
}

} // namespace mkcontract::coedit

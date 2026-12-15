#pragma once

#include "mkcontract/Coedit.h"

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Co-edit session (docs/CONTRACT.md "Co-edit session"): the ordering server and the messages between it and the editors, without sockets.
// The server numbers every op in the order it gets them and sends them to everybody (the sender too, as the answer to its op); every editor
// applies them in that order with the same rules, so all end up with the same scene. Messages are one line each, tab separated parts,
// text parts written with escapeText().
//   editor -> server   hello|<proto>|<hash>|<name>   op|<cseq>|<op>   ids   bye
//   server -> editor   welcome|<peer>|<seq>|<idStart>|<idCount>|<peers>|<scene text>   reject|<reason>
//                      op|<seq>|<peer>|<cseq>|<ok 0/1>|<op>   ids|<start>|<count>   peers|<n>
namespace mkcontract::coedit {

inline constexpr uint32_t kProtocol = 1;

class Server {
public:
    struct Out {
        uint32_t peer;
        std::string line;
    };
    // The scene as the host has it; hash: what two editors must share to join (editor version and object kinds); idBlock: ids handed out at a time
    Server(const std::string& sceneText, std::string hash, uint32_t idBlock = 1000);

    bool valid() const { return m_valid; }
    const std::string& error() const { return m_error; }
    // A transport connection came, left, or sent a line. The answers are lines for peers (maybe other than the sender)
    std::vector<Out> receive(uint32_t peer, std::string_view line);
    std::vector<Out> disconnect(uint32_t peer);

    const Doc& doc() const { return m_doc; }
    uint64_t seq() const { return m_seq; }
    size_t participants() const { return m_joined.size(); }
    uint64_t opsDropped() const { return m_dropped; }

private:
    std::vector<Out> grant(uint32_t peer, const char* what);
    void broadcast(std::vector<Out>& out, const std::string& line) const;

    Doc m_doc;
    std::string m_hash;
    uint32_t m_idBlock;
    uint32_t m_nextIds = 1;
    uint64_t m_seq = 0;
    uint64_t m_dropped = 0;
    std::map<uint32_t, std::string> m_joined; // peer -> name
    bool m_valid = false;
    std::string m_error;
};

// What a line from the server says
struct ServerEvent {
    enum class Kind { Welcome, Reject, Op, Ids, Peers } kind = Kind::Peers;
    uint32_t peer = 0;     // Welcome: your peer number; Op: who sent it
    uint64_t seq = 0;      // Welcome: ops so far (the scene text has them all); Op: its number
    uint32_t idStart = 0;  // Welcome, Ids
    uint32_t idCount = 0;
    uint32_t peers = 0;    // Welcome, Peers: how many are in
    uint32_t cseq = 0;     // Op: the sender's own number of it
    bool ok = true;        // Op: false = the rules dropped it
    Op op;
    std::string text;      // Welcome: the scene; Reject: why
};
bool parseServerLine(std::string_view line, ServerEvent& out, std::string& error);

std::string helloLine(const std::string& hash, const std::string& name);
std::string opLine(uint32_t cseq, const Op& op);
std::string idsLine();
std::string byeLine();

// The ids an editor may give new objects (blocks from the server). take() 0 = used up
class IdPool {
public:
    void add(uint32_t start, uint32_t count) {
        if (count) m_blocks.push_back({start, count});
    }
    uint32_t take();
    uint32_t left() const;
    void clear() { m_blocks.clear(); }

private:
    struct Block {
        uint32_t next, count;
    };
    std::deque<Block> m_blocks;
};

} // namespace mkcontract::coedit

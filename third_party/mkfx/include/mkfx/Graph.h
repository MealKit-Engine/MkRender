#pragma once

// Node graphs of emitters (Effect.h Graph): particle behavior of a user's own without C++. A graph has up to three results, each run at its moment:
//   birth   once per particle: where it starts, how fast, how long it lives, its angle, and what it remembers
//   step    every step: a force, or its velocity or place outright, whether it is gone, and what it remembers from now on
//   look    whenever it is drawn: size, color, alpha, angle
// A pin of a result that nothing is connected to leaves that value to the emitter's fields, so a graph adds to them.
//
// compile() turns a graph into a short program of one list of instructions for the processor (Machine) and the graphics card (mkrender
// shaders/GpuGraph.hlsli, the same operations), so a graph needs no shader compiler: an edit shows at once, in MkFx and in a running game.
// Places, directions and velocities in a graph are seen from the effect: from its place, along its axes. Colors are sRGB, 0..1.
#include "mkfx/Effect.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mkfx {

// ---------------------------------------------------------------- Kinds of nodes

// What an input pin takes while nothing is connected, besides the numbers typed on it
enum class PinSource : uint8_t { Typed, Position, Life, Nothing }; // Nothing: of a result, which leaves the value alone

struct GraphPin {
    const char* name; // in the file and on screen
    int width;        // 1 or 3 numbers; 0: as many as the widest of the node's pins without a width of their own
    Vec3 number{};
    PinSource source = PinSource::Typed;
};

enum class GraphOwn : uint8_t { None, Number, Vector, Color, Curve, Gradient, Param, Formula, Note }; // what is edited on the node itself

struct GraphKind {
    const char* key;     // in the file
    const char* label;   // English; a tool shows these three through tr()
    const char* tooltip;
    const char* group;   // "Result", "Particle", "Effect", "Value", "Math", "Motion"
    std::vector<GraphPin> in, out;
    GraphOwn own = GraphOwn::None;
};
const std::vector<GraphKind>& graphKinds();
const GraphKind* findGraphKind(std::string_view key);

// ---------------------------------------------------------------- Editing

inline constexpr size_t kMaxGraphNodes = 256;

const GraphNode* findNode(const Graph& graph, int id);
GraphNode* findNode(Graph& graph, int id);
int addNode(Graph& graph, std::string_view kind, float x, float y); // its number; 0: no such kind, a second of a result, or too many
void removeNode(Graph& graph, int id);
bool connect(Graph& graph, const GraphLink& link); // takes the place of what fed the input; false: no such pin, or it would go around in a circle
void disconnect(Graph& graph, const GraphLink& link);

// The lines of a graph ("node ...", "set ...", "link ..."), and one of them read into it. why: what is wrong with a line that is left out
std::string writeGraph(const Graph& graph);
bool isGraphLine(std::string_view line);
bool readGraphLine(Graph& graph, std::string_view line, std::string* why = nullptr);
bool readGraph(Graph& graph, std::string_view text); // all of them; false: some were left out

// The chosen nodes and the links among them as text for the clipboard, and back under new numbers (returned), moved by dx, dy. A result that the
// graph has already is left out
std::string copyNodes(const Graph& graph, const std::vector<int>& ids);
std::vector<int> pasteNodes(Graph& graph, std::string_view text, float dx, float dy);
// The effect's parameters a graph reads, each once
std::vector<std::string> graphParams(const Graph& graph);

// ---------------------------------------------------------------- The program

enum class GraphPhase : uint8_t { Birth, Step, Look };
inline constexpr size_t kGraphPhases = 3;

// What a program knows of a particle
enum class GraphInput : uint8_t { Position, Velocity, Age, Life, Lifetime, Number, MemoryA, MemoryB, MemoryC, MemoryD, Size, Color, Alpha, Step, Count };
// What it gives. The bits of Program::Part::outputs
enum class GraphOutput : uint8_t { Position, Velocity, Lifetime, Angle, MemoryA, MemoryB, MemoryC, MemoryD, Force, Kill, Size, Color, Alpha, Count };

// Operations: dst = f(a, b, c), on three numbers at once or on one. The same numbers stand in mkrender shaders/GpuGraph.hlsli
enum class GraphOp : uint8_t {
    Input,     // aux: GraphInput
    Output,    // aux: GraphOutput, a: the value
    Add, Subtract, Multiply, Divide, // by 0: 0
    Min, Max,
    Mix,       // a to b by c
    Power,     // of a below 0: 0
    Abs, Floor, Fraction,
    Modulo,    // the rest of a / b, never below 0 for b above 0
    Sine, Cosine, // of a whole turns
    Smooth,    // 0 at a, 1 at b, smoothly between by c
    Above,     // 1 while a > b, else 0
    Choose,    // a where c isn't 0, else b
    Dot, Cross, Length, Normalize,
    Part,      // aux: 0..2, one number of a
    Combine,   // x of a, b and c
    Random,    // 0..1, the particle's own. aux: which
    RandomVector, RandomDirection,
    Noise,     // one number, -1..1, at the place a
    NoiseVector,
    Swirl,     // the curl of the noise
    Turn,      // a by the rotation b (a constant)
    Around,    // a about the axis b by c turns
    Curve,     // at a (0..1): 16 numbers from the constant b on
    Gradient,  // 16 constants
    GradientAlpha,
    Count
};

// An instruction is two words: op | dst << 8 | aux << 16, and a | b << 9 | c << 18 | single a << 27 | single b << 28 | single c << 29 | single dst << 30
// (single: one number, which stands for all three). An operand below kGraphRegisters is a register, the others are constants
inline constexpr uint32_t kGraphRegisters = 24, kGraphConstants = 400, kGraphInstructions = 256; // the last: of each phase
inline constexpr uint32_t kGraphTable = 16; // points of a curve

struct Vec4 {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
    bool operator==(const Vec4&) const = default;
};

struct Program {
    struct Constant {
        enum class From : uint8_t { Literal, Param, ParamAlpha, Place, Velocity, Turn, Back, Time }; // Turn: the effect's rotation, Back: the other way around
        From from = From::Literal;
        Vec4 value;
        std::string param;
        bool operator==(const Constant&) const = default;
    };
    struct Part {
        uint32_t first = 0, count = 0;     // instructions
        uint32_t inputs = 0, outputs = 0;  // bits by GraphInput and GraphOutput
    };
    std::vector<Constant> constants; // the first `plain` ones are values, the rest are the points of curves
    uint32_t plain = 0;
    std::vector<uint32_t> code;
    Part parts[kGraphPhases];
    const Part& part(GraphPhase phase) const { return parts[static_cast<size_t>(phase)]; }
    bool has(GraphPhase phase) const { return part(phase).count != 0; }
    bool empty() const { return code.empty(); }
};

struct GraphProblem {
    int node = 0; // 0: the whole graph
    std::string message; // English
};
// params: the effect's, for the names a graph uses. A graph that is too long gives an empty program (the emitter plays as without one)
Program compile(const Graph& graph, const std::vector<Param>& params, std::vector<GraphProblem>* problems = nullptr);

// The state of a play that the constants come from
struct GraphFrame {
    Vec3 place, velocity; // in the world
    Quat rotation;
    float time = 0.0f;
};
std::vector<Vec4> constantsOf(const Program& program, const std::vector<Param>& params, const GraphFrame& frame);
// The program as the graphics card reads it (mkrender GpuParticlesDraw::graph)
std::vector<uint32_t> packed(const Program& program, const std::vector<Vec4>& constants);

// ---------------------------------------------------------------- The processor

// Runs a program for up to kMost particles at a time
class Machine {
public:
    static constexpr uint32_t kMost = 64;
    using Lane = std::array<float, kMost>;

    // program and constants have to stay until the last run
    Machine(const Program& program, const std::vector<Vec4>& constants, uint32_t most = kMost);

    // Filled before run(): those of Part::inputs, and `seed`. An input of one number is its [0]
    std::array<std::array<Lane, 3>, static_cast<size_t>(GraphInput::Count)> in;
    std::array<uint32_t, kMost> seed;
    // What the program gave: those of Part::outputs
    std::array<std::array<Lane, 3>, static_cast<size_t>(GraphOutput::Count)> out;

    void run(GraphPhase phase, uint32_t count); // count: at most `most`

    void set(GraphInput what, uint32_t i, float v) { in[static_cast<size_t>(what)][0][i] = v; }
    void set(GraphInput what, uint32_t i, Vec3 v) {
        auto& to = in[static_cast<size_t>(what)];
        to[0][i] = v.x, to[1][i] = v.y, to[2][i] = v.z;
    }
    float get(GraphOutput what, uint32_t i) const { return out[static_cast<size_t>(what)][0][i]; }
    Vec3 get3(GraphOutput what, uint32_t i) const {
        const auto& from = out[static_cast<size_t>(what)];
        return {from[0][i], from[1][i], from[2][i]};
    }

private:
    using Register = std::array<Lane, 3>;
    const Program& m_program;
    const std::vector<Vec4>& m_constants;
    std::vector<Register> m_plain; // the constants, one copy per particle
    std::array<Register, kGraphRegisters> m_registers;
};

inline constexpr uint32_t bitOf(GraphInput what) { return 1u << static_cast<uint32_t>(what); }
inline constexpr uint32_t bitOf(GraphOutput what) { return 1u << static_cast<uint32_t>(what); }

} // namespace mkfx

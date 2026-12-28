// Every tr("...")/trf("...") text and panel title in tool/*.cpp has its line in every strings/<code>.txt
// (engine docs/TOOL_DESIGN.md section 4: every visible string goes through tr())
#include <mkkit/StringsTest.h>

int main() { return mkkit::checkStrings(TOOL_SOURCE_DIR, STRINGS_DIR); }

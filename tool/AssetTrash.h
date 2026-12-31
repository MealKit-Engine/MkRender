#pragma once

// Folders and deleting in the Assets window. A deleted asset is never erased: it moves to <project>/build/trash/<n>/ and comes
// back from there. Assets are named by their path under assets ("models/props"), a file or a folder. Renaming and moving are
// mkcontract's (References.h). Errors are English texts for tr(), "" when it worked.
#include <mkcontract/References.h>

#include <string>
#include <vector>

namespace mkrender::tool::assettrash {

// Makes a folder; its path has the folder it goes into ("models/props")
std::string createFolder(const std::string& project, const std::string& folder);
// Every folder under assets, sorted
std::vector<std::string> folders(const std::string& project);
// Folders with no file anywhere below them, sorted
std::vector<std::string> emptyFolders(const std::string& project);
// The files that go when this is deleted (the file itself, or all of the folder's)
std::vector<std::string> filesOf(const std::string& project, const std::string& asset);
// The places that name what would be deleted, without those inside it
std::vector<mkcontract::AssetUse> uses(const std::string& project, const std::string& asset);

// Moves it to the trash
std::string remove(const std::string& project, const std::string& asset);
// Is there anything restore() can bring back
bool canRestore(const std::string& project);
// Brings the newest deleted asset back to where it was; asset says which. Never over something that is there again
std::string restore(const std::string& project, std::string* asset = nullptr);

} // namespace mkrender::tool::assettrash

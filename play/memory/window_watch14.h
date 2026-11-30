#pragma once
#include "follow14.h"
#include <array>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>
namespace play::realgame {
// The program file is the build of the real game whose memory is read (its image header as verifiedFieldImage).
// Only such a program is kept as the real game's (RealGameMode::WINDOW_FILE) and found by itself: a window of
// another program that shows the real game's pictures is not.
inline bool verifiedFieldProgramFile14(const std::wstring& program){
    if(program.empty())return false;
    std::ifstream in(std::filesystem::path(program),std::ios::binary);
    std::array<uint8_t,4096> bytes{};
    in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
    return verifiedFieldImage(readImageHeader(bytes.data(),size_t(in.gcount())));
}
// A user-selected window is retained until explicitly stopped. A remembered
// path was saved only after an earlier screen was identified.
// Neither selection authorizes any memory sample, pose, or input.
inline bool sameRememberedProgram14(const std::wstring& selected,const std::wstring& remembered){
    return !selected.empty() && !remembered.empty() && _wcsicmp(selected.c_str(),remembered.c_str())==0;
}
inline bool keepSelectedWindow14(bool userSelected,bool remembered){
    return userSelected || remembered;
}
}

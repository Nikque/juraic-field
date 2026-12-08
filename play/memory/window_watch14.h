#pragma once
#include "follow14.h"
#include <array>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>
namespace play::realgame {
// The program file is the build of the real game whose memory is read (its image header as verifiedFieldImage).
// Only such a program's window is found and read as the real game's: a window of another program that shows the
// real game's pictures is not.
inline bool verifiedFieldProgramFile14(const std::wstring& program){
    if(program.empty())return false;
    std::ifstream in(std::filesystem::path(program),std::ios::binary);
    std::array<uint8_t,4096> bytes{};
    in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
    return verifiedFieldImage(readImageHeader(bytes.data(),size_t(in.gcount())));
}
// A window that may be the real game's: the file of its program and the area inside it.
struct GameWindowCandidate14 {
    std::wstring program;
    long area = 0;
};
// The window the mode of the real game reads, with or without the memory read (the picture way alike): the largest of
// those whose program is the real game's build (-1: none). The window in front is not chosen for being in front, and
// the program is not kept anywhere: the real game's window is found again this way each time. The file of each
// program is read once.
inline int pickGameWindow14(const std::vector<GameWindowCandidate14>& windows){
    std::vector<std::pair<std::wstring,bool>> programs;
    int found=-1;long best=0;
    for(size_t i=0;i<windows.size();++i){
        const auto& w=windows[i];
        if(w.program.empty())continue;
        bool verified=false,known=false;
        for(const auto& [name,good]:programs)
            if(_wcsicmp(name.c_str(),w.program.c_str())==0)verified=good,known=true;
        if(!known)programs.emplace_back(w.program,verified=verifiedFieldProgramFile14(w.program));
        if(verified && w.area>best)found=int(i),best=w.area;
    }
    return found;
}
// A user-selected window, or the window of the real game's build found by itself, is retained until explicitly
// stopped. Neither authorizes any memory sample, pose, or input.
inline bool keepSelectedWindow14(bool userSelected,bool remembered){
    return userSelected || remembered;
}
}

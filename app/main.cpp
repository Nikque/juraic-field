#include "../generator/generator.h"
#include "console_output.h"
#include <clocale>
#include <string_view>
#ifndef _WIN32
#include <unistd.h>
#endif

namespace {
bool englishConsole() {
#ifdef _WIN32
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) &&
           GetConsoleMode(GetStdHandle(STD_ERROR_HANDLE), &mode) &&
           PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_JAPANESE;
#else
    const char* locale = std::setlocale(LC_MESSAGES, "");
    return isatty(STDOUT_FILENO) && isatty(STDERR_FILENO) &&
           (!locale || !std::string_view(locale).starts_with("ja"));
#endif
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
#else
int main(int argc, char* argv[]) {
#endif
    juraic::GeneratorHooks options;
    options.english = englishConsole();
    bool help = false;
    std::filesystem::path config = "config.ini";
    for (int i = 1; i < argc; ++i) {
        const std::filesystem::path arg(argv[i]);
        if (arg == "--language=en") options.english = true;
        else if (arg == "--language=ja") options.english = false;
        else if (arg == "--language=auto") options.english = englishConsole();
        else if (arg == "--help") help = true;
        else config = arg;
    }
    if (help) {
        ConsoleOutputEncoding encoding;
        std::cout << "random_19_chain [config.ini] [--language=auto|ja|en]\n"
                  << (options.english ? "Generate chain boards. Redirected output defaults to Japanese.\n"
                                      : "連鎖盤面を生成します。出力をファイルに送るときの既定は日本語です。\n");
        return 0;
    }
    return juraic::runGenerator(config, &options);
}

#include <iostream>
#include <filesystem>
#include <string_view>

namespace solis::examples {

inline std::string clean_filename(const char* filepath) { return std::filesystem::path(filepath).filename().string(); }

inline void log_file_info(const char* file, std::string_view msg) {
    std::string filename = std::filesystem::path(file).filename().string();
    std::cout << "\n\n    \033[1;36m" << filename << "    ---    " << msg << "\033[0m"
              << "\n\n";
}

}  // namespace solis::examples

#define EXAMPLE_LOG(msg) solis::examples::log_file_info(__FILE__, msg)

#include <algorithm>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace demo {

class Buffer {
public:
    explicit Buffer(std::vector<std::string> lines)
        : lines_(std::move(lines)) {}

    [[nodiscard]] std::optional<std::string> find(std::string_view needle) const {
        for (const auto& line : lines_) {
            if (line.find(needle) != std::string::npos) {
                return line;
            }
        }
        return std::nullopt;
    }

private:
    std::vector<std::string> lines_;
};

} // namespace demo

int main() {
    demo::Buffer buffer({
        "class Main {",
        "    public static void main(String[] args) {}",
        "}",
    });

    if (auto match = buffer.find("public")) {
        std::cout << "Found: " << *match << '\n';
    }

    return 0;
}

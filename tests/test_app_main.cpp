#include <fstream>
#include <string>

int main(int argc, char** argv) {
  std::string marker;
  std::string text;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--marker" && i + 1 < argc) {
      marker = argv[++i];
    } else {
      text += a + "\n";
    }
  }
  if (!marker.empty()) {
    std::ofstream out(marker, std::ios::binary | std::ios::trunc);
    out << "started\n" << text;
  }
  return 0;
}

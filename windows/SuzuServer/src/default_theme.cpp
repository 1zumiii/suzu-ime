#include "default_theme.h"

#include <filesystem>
#include <fstream>

namespace suzu::win::server {

void MarkNewUserForDefaultTheme(const std::wstring& rime_dir) {
  if (rime_dir.empty()) return;
  const std::filesystem::path dir(rime_dir);
  std::error_code ec;
  if (std::filesystem::exists(dir / L"suzu_appearance.json", ec) ||
      std::filesystem::exists(dir / L"installation.yaml", ec)) {
    return;
  }
  std::ofstream(dir / L".default-theme-pending").close();
}

}  // namespace suzu::win::server

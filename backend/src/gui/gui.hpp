#pragma once

#include <string>

namespace ledger {

int run_gui(const std::string &database_path, int port, const std::string &web_root);

} // namespace ledger

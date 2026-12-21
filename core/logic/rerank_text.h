#pragma once

#include <string>
#include <vector>

namespace suzu::logic::rerank_text {

std::string now_hms(const char * fmt);
size_t char_len_at(const std::string & s, size_t i);
std::vector<std::string> lua_chars(const std::string & s);
int common_chars(const std::string & a, const std::string & b);
std::string tail_chars(const std::string & s, int n);
bool is_w_or_p(unsigned char c);
std::string mixed_spaces(const std::string & s);

}  // namespace suzu::logic::rerank_text

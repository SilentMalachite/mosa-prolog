#pragma once

// Unicode スカラ値 1 字の UTF-8 符号化。定義は 1 か所に集約し、非スカラ値から不正 UTF-8 を作らせない。
#include <string>

namespace mosa {

// スカラ値（U+0000..U+D7FF、U+E000..U+10FFFF）以外では std::abort() で止まる。
void append_utf8_code(std::string& text, char32_t code);

}  // namespace mosa

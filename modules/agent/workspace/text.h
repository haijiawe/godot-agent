#pragma once

#include "core/string/ustring.h"

namespace agent {

struct TextFile {
	Vector<uint8_t> bytes;
	String text;
	bool bom = false;
};

bool decode_utf8(const Vector<uint8_t> &p_bytes, String &r_text, bool &r_bom, String &r_message);
bool read_text_file(const String &p_absolute, int64_t p_max_bytes, TextFile &r_file, String &r_code, String &r_message);

} // namespace agent

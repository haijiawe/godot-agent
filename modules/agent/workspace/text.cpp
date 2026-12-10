#include "workspace/text.h"

#include "workspace/workspace_util.h"

namespace agent {

bool decode_utf8(const Vector<uint8_t> &p_bytes, String &r_text, bool &r_bom, String &r_message) {
	r_bom = false;
	r_text = String();
	int offset = 0;
	if (p_bytes.size() >= 3 && p_bytes[0] == 0xEF && p_bytes[1] == 0xBB && p_bytes[2] == 0xBF) {
		r_bom = true;
		offset = 3;
	}
	const int n = p_bytes.size();
	for (int i = offset; i < n;) {
		const uint8_t c = p_bytes[i];
		if (c == 0) {
			r_message = "file contains NUL bytes and is not UTF-8 text";
			return false;
		}
		int count = 0;
		uint32_t cp = 0;
		if (c < 0x80) {
			count = 1;
			cp = c;
		} else if ((c & 0xE0) == 0xC0) {
			count = 2;
			cp = c & 0x1F;
		} else if ((c & 0xF0) == 0xE0) {
			count = 3;
			cp = c & 0x0F;
		} else if ((c & 0xF8) == 0xF0) {
			count = 4;
			cp = c & 0x07;
		} else {
			r_message = vformat("invalid UTF-8 leading byte at offset %d", i);
			return false;
		}
		if (i + count > n) {
			r_message = vformat("truncated UTF-8 sequence at offset %d", i);
			return false;
		}
		for (int j = 1; j < count; j++) {
			const uint8_t cc = p_bytes[i + j];
			if ((cc & 0xC0) != 0x80) {
				r_message = vformat("invalid UTF-8 continuation byte at offset %d", i + j);
				return false;
			}
			cp = (cp << 6) | (cc & 0x3F);
		}
		if (count == 2 && cp < 0x80) {
			r_message = vformat("overlong UTF-8 sequence at offset %d", i);
			return false;
		}
		if (count == 3 && cp < 0x800) {
			r_message = vformat("overlong UTF-8 sequence at offset %d", i);
			return false;
		}
		if (count == 4 && cp < 0x10000) {
			r_message = vformat("overlong UTF-8 sequence at offset %d", i);
			return false;
		}
		if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
			r_message = vformat("invalid Unicode code point at offset %d", i);
			return false;
		}
		i += count;
	}
	if (n == offset) {
		return true;
	}
	r_text = String::utf8(reinterpret_cast<const char *>(p_bytes.ptr() + offset), n - offset);
	return true;
}

bool read_text_file(const String &p_absolute, int64_t p_max_bytes, TextFile &r_file, String &r_code, String &r_message) {
	if (!workspace_util::read_file_bytes(p_absolute, p_max_bytes, r_file.bytes, r_code, r_message)) {
		return false;
	}
	if (!decode_utf8(r_file.bytes, r_file.text, r_file.bom, r_message)) {
		r_code = "decode_failed";
		return false;
	}
	return true;
}

} // namespace agent

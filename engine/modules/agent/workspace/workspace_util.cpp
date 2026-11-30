#include "workspace/workspace_util.h"

#include "core/config/project_settings.h"
#include "core/crypto/hashing_context.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/variant.h"

namespace agent {
namespace workspace_util {

bool read_file_bytes(const String &p_absolute, int64_t p_max_bytes, Vector<uint8_t> &r_bytes, String &r_code, String &r_message) {
	Error err = OK;
	r_bytes = FileAccess::get_file_as_bytes(p_absolute, &err);
	if (err != OK) {
		r_code = err == ERR_FILE_NOT_FOUND ? "not_found" : "io_error";
		r_message = vformat("cannot read file (error %d)", int(err));
		return false;
	}
	if (int64_t(r_bytes.size()) > p_max_bytes) {
		r_code = "too_large";
		r_message = vformat("file is %d bytes; limit is %d", r_bytes.size(), p_max_bytes);
		return false;
	}
	return true;
}

static String hex_byte(uint8_t p_byte) {
	static const char hex_digits[] = "0123456789abcdef";
	String out;
	out += hex_digits[p_byte >> 4];
	out += hex_digits[p_byte & 0x0f];
	return out;
}

String sha256_hex(const Vector<uint8_t> &p_bytes) {
	Ref<HashingContext> ctx;
	ctx.instantiate();
	if (ctx.is_valid() && ctx->start(HashingContext::HASH_SHA256) == OK) {
		PackedByteArray chunk;
		chunk.resize(p_bytes.size());
		if (!p_bytes.is_empty()) {
			memcpy(chunk.ptrw(), p_bytes.ptr(), p_bytes.size());
		}
		if (ctx->update(chunk) == OK) {
			const PackedByteArray digest = ctx->finish();
			String out;
			for (int i = 0; i < digest.size(); i++) {
				out += hex_byte(digest[i]);
			}
			return out;
		}
	}
	return String();
}

bool make_dir_recursive(const String &p_path, String &r_code, String &r_message) {
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (da.is_null()) {
		r_code = "io_error";
		r_message = "cannot create filesystem access";
		return false;
	}
	const Error err = da->make_dir_recursive(p_path);
	if (err != OK && !da->dir_exists(p_path)) {
		r_code = "io_error";
		r_message = vformat("cannot create directory (error %d)", int(err));
		return false;
	}
	return true;
}

bool write_file_bytes(const String &p_absolute, const Vector<uint8_t> &p_bytes, String &r_code, String &r_message) {
	Ref<FileAccess> f = FileAccess::open(p_absolute, FileAccess::WRITE);
	if (f.is_null()) {
		r_code = "io_error";
		r_message = "cannot open temporary file for writing";
		return false;
	}
	if (!p_bytes.is_empty()) {
		f->store_buffer(p_bytes.ptr(), p_bytes.size());
	}
	f->flush();
	const Error close_err = f->get_error();
	f.unref();
	if (close_err != OK) {
		r_code = "io_error";
		r_message = vformat("write failed (error %d)", int(close_err));
		return false;
	}
	return true;
}

String txn_id() {
	static uint64_t counter = 0;
	counter++;
	return vformat("%s-%d", Time::get_singleton()->get_datetime_string_from_system(false, true).replace(":", "").replace("-", "").replace("T", "-"), counter);
}

String backup_dir_for(const String &p_txn) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	const String root = settings != nullptr ? settings->globalize_path("res://") : String();
	return root.path_join(".godot/agent/backup").path_join(p_txn);
}

bool copy_to_backup(const String &p_absolute, const String &p_txn, String &r_backup_absolute, String &r_code, String &r_message) {
	Vector<uint8_t> bytes;
	if (!read_file_bytes(p_absolute, 64 * 1024 * 1024, bytes, r_code, r_message)) {
		return false;
	}
	const String dir = backup_dir_for(p_txn);
	if (!make_dir_recursive(dir, r_code, r_message)) {
		return false;
	}
	const String base = p_absolute.get_file();
	r_backup_absolute = dir.path_join(base);
	if (!write_file_bytes(r_backup_absolute, bytes, r_code, r_message)) {
		return false;
	}
	return true;
}

bool restore_backup(const String &p_backup_absolute, const String &p_absolute, String &r_code, String &r_message) {
	Vector<uint8_t> bytes;
	if (!read_file_bytes(p_backup_absolute, 64 * 1024 * 1024, bytes, r_code, r_message)) {
		return false;
	}
	return write_file_bytes(p_absolute, bytes, r_code, r_message);
}

bool file_exists(const String &p_absolute) {
	return FileAccess::exists(p_absolute);
}

bool dir_exists(const String &p_absolute) {
	return DirAccess::dir_exists_absolute(p_absolute);
}

bool remove_file(const String &p_absolute, String &r_code, String &r_message) {
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (da.is_null()) {
		r_code = "io_error";
		r_message = "cannot create filesystem access";
		return false;
	}
	const Error err = da->remove(p_absolute);
	if (err != OK) {
		r_code = "io_error";
		r_message = vformat("cannot remove file (error %d)", int(err));
		return false;
	}
	return true;
}

} // namespace workspace_util
} // namespace agent

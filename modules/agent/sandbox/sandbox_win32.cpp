/**************************************************************************/
/*  sandbox_win32.cpp                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "sandbox.h"

#ifdef WINDOWS_ENABLED

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "core/config/project_settings.h"
#include "core/crypto/hashing_context.h"
#include "core/io/dir_access.h"
#include "core/os/time.h"

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include <string>
#include <vector>

namespace agent {

namespace {

// PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES. Spelled as the literal value
// because some SDK configurations do not define the macro below Win8.
constexpr DWORD PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES_VALUE = 0x00020009;

std::wstring _wide(const String &p_text) {
	Char16String buffer = p_text.utf16();
	return std::wstring(reinterpret_cast<const wchar_t *>(buffer.get_data()));
}

String _from_wide(const wchar_t *p_text) {
	return String(p_text);
}

void _set_win32_error(String &r_error, const char *p_what, DWORD p_code) {
	r_error = String(p_what) + " failed with Win32 error " + itos((int64_t)p_code);
}

// Stable key for the AppContainer name derived from the workspace root. Six
// digest bytes are plenty to keep names distinct per project.
String _sandbox_key(const String &p_root) {
	Ref<HashingContext> ctx;
	ctx.instantiate();
	ctx->start(HashingContext::HASH_SHA256);
	ctx->update(p_root.replace("\\", "/").to_lower().to_utf8_buffer());
	const PackedByteArray digest = ctx->finish();
	String hex;
	for (int i = 0; i < 6; i++) {
		hex += vformat("%02x", int(digest[i]));
	}
	return hex;
}

typedef long(WINAPI *DeriveAppContainerSidFn)(LPCWSTR, PSID *);
typedef long(WINAPI *CreateAppContainerProfileFn)(LPCWSTR, LPCWSTR, LPCWSTR, PSID_AND_ATTRIBUTES, DWORD, PSID *);

// Packaged-app capability SID for a stable name. Derivation needs no
// administrator rights, which is what makes this backend usable from a
// standard user session where CreateProcessWithTokenW and CreateProcessAsUser
// are both unavailable (no SeImpersonate / SeAssignPrimaryToken privilege).
//
// The profile is registered first: a SID that was only derived and never
// registered makes CreateProcess fail with a plain ERROR_FILE_NOT_FOUND, which
// is indistinguishable from a missing executable.
PSID _derive_appcontainer_sid(const String &p_name, String &r_sid_text, String &r_error) {
	static DeriveAppContainerSidFn fn = nullptr;
	static CreateAppContainerProfileFn create_fn = nullptr;
	static bool resolved = false;
	if (!resolved) {
		resolved = true;
		HMODULE module = LoadLibraryW(L"userenv.dll");
		if (module != nullptr) {
			fn = reinterpret_cast<DeriveAppContainerSidFn>(
					GetProcAddress(module, "DeriveAppContainerSidFromAppContainerName"));
			create_fn = reinterpret_cast<CreateAppContainerProfileFn>(
					GetProcAddress(module, "CreateAppContainerProfile"));
		}
	}
	if (fn == nullptr) {
		r_error = "DeriveAppContainerSidFromAppContainerName is unavailable on this host";
		return nullptr;
	}
	const std::wstring name = _wide(p_name);
	if (create_fn != nullptr) {
		PSID profile_sid = nullptr;
		const long create_hr = create_fn(name.c_str(), L"Godot Agent Sandbox",
				L"Confined execution for Godot agent plugin tools", nullptr, 0, &profile_sid);
		if (profile_sid != nullptr) {
			FreeSid(profile_sid);
		}
		// ERROR_ALREADY_EXISTS means a previous run registered it already.
		const long already = (long)0x800700B7;
		if (create_hr != 0 && create_hr != already) {
			r_error = "CreateAppContainerProfile failed (hr=" + itos((int64_t)create_hr) + ")";
			return nullptr;
		}
	}
	PSID sid = nullptr;
	const long hr = fn(name.c_str(), &sid);
	if (hr != 0 || sid == nullptr) {
		r_error = "DeriveAppContainerSidFromAppContainerName failed (hr=" + itos((int64_t)hr) + ")";
		return nullptr;
	}
	LPWSTR text = nullptr;
	if (ConvertSidToStringSidW(sid, &text)) {
		r_sid_text = _from_wide(text);
		LocalFree(text);
	}
	return sid;
}

bool _sid_from_text(const String &p_text, PSID *r_sid, String &r_error) {
	const std::wstring text = _wide(p_text);
	if (!ConvertStringSidToSidW(text.c_str(), r_sid)) {
		_set_win32_error(r_error, "ConvertStringSidToSidW", GetLastError());
		return false;
	}
	return true;
}

// Environment block for a confined child. The parent block is reused so PATH,
// SystemRoot and the toolchain variables still work, but two things are fixed:
// every name that looks like a credential is dropped (the editor's own tokens
// must not be readable by a spawned command), and the hidden per-drive
// `=<letter>:` entry for the working directory is added. Without that entry a
// child started in `D:\…` resolves relative paths against the wrong drive and
// both `dir` and `attrib` fail with "Access is denied" / "Path not found".
std::vector<wchar_t> _build_environment(const std::wstring &p_cwd) {
	const wchar_t *block = GetEnvironmentStringsW();
	std::wstring out;
	if (block != nullptr) {
		const wchar_t *cursor = block;
		while (*cursor != 0) {
			const std::wstring entry = cursor;
			cursor += entry.size() + 1;
			if (entry[0] == L'=') {
				continue;
			}
			const size_t split = entry.find(L'=');
			if (split == std::wstring::npos) {
				continue;
			}
			std::wstring name = entry.substr(0, split);
			for (size_t i = 0; i < name.size(); i++) {
				name[i] = (wchar_t)towupper(name[i]);
			}
			bool secret = false;
			const wchar_t *markers[] = { L"KEY", L"TOKEN", L"SECRET", L"PASSWORD", L"PASSWD",
				L"CREDENTIAL", L"AUTH", L"SESSION", L"COOKIE", L"PRIVATE" };
			for (const wchar_t *marker : markers) {
				if (name.find(marker) != std::wstring::npos) {
					secret = true;
					break;
				}
			}
			if (secret) {
				continue;
			}
			out += entry;
			out.push_back(0);
		}
		FreeEnvironmentStringsW(const_cast<LPWSTR>(block));
	}
	if (p_cwd.size() >= 2 && p_cwd[1] == L':') {
		out += L'=';
		out.push_back((wchar_t)towupper(p_cwd[0]));
		out += L":=";
		out += p_cwd;
		out.push_back(0);
	}
	out.push_back(0);
	return std::vector<wchar_t>(out.begin(), out.end());
}

// Canonical DOS path for an existing object, or a lexically simplified path
// when the target does not exist yet.
bool _canonical_name(const String &p_input, String &r_out, String &r_error) {
	String path = p_input;
	if (path.is_relative_path()) {
		ProjectSettings *settings = ProjectSettings::get_singleton();
		if (settings) {
			path = settings->globalize_path(path);
		}
	}
	if (path.is_empty()) {
		r_error = "empty path";
		return false;
	}
	const std::wstring wide = _wide(path);
	HANDLE handle = CreateFileW(wide.c_str(), 0,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		r_out = path.simplify_path();
		return true;
	}
	std::wstring buffer(32768, L'\0');
	const DWORD length = GetFinalPathNameByHandleW(handle, buffer.data(),
			(DWORD)buffer.size(), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
	CloseHandle(handle);
	if (length == 0 || length >= buffer.size()) {
		_set_win32_error(r_error, "GetFinalPathNameByHandleW", GetLastError());
		return false;
	}
	String out = _from_wide(buffer.c_str());
	if (out.begins_with("\\\\?\\UNC\\")) {
		out = "\\\\" + out.substr(8);
	} else if (out.begins_with("\\\\?\\")) {
		out = out.substr(4);
	}
	r_out = out.replace("\\", "/").simplify_path();
	return true;
}

bool _acl_granted(PSID p_sid, PACL p_dacl, ACCESS_MASK p_mask) {
	if (p_dacl == nullptr) {
		return false;
	}
	for (DWORD i = 0; i < p_dacl->AceCount; i++) {
		LPVOID ace_ptr = nullptr;
		if (!GetAce(p_dacl, i, &ace_ptr)) {
			continue;
		}
		ACCESS_ALLOWED_ACE *ace = reinterpret_cast<ACCESS_ALLOWED_ACE *>(ace_ptr);
		if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) {
			continue;
		}
		if (!EqualSid(reinterpret_cast<PSID>(&ace->SidStart), p_sid)) {
			continue;
		}
		if ((ace->Mask & p_mask) == p_mask) {
			return true;
		}
	}
	return false;
}

// Grants p_mask on p_path to p_sid, inheriting into children. Idempotent: an
// existing allow ACE that already covers the mask short-circuits.
bool _grant_sid(const String &p_path, PSID p_sid, ACCESS_MASK p_mask, String &r_error) {
	const std::wstring wide = _wide(p_path);
	PACL old_dacl = nullptr;
	PSECURITY_DESCRIPTOR descriptor = nullptr;
	DWORD status = GetNamedSecurityInfoW(const_cast<LPWSTR>(wide.c_str()), SE_FILE_OBJECT,
			DACL_SECURITY_INFORMATION, nullptr, nullptr, &old_dacl, nullptr, &descriptor);
	if (status != ERROR_SUCCESS) {
		_set_win32_error(r_error, "GetNamedSecurityInfoW", status);
		return false;
	}
	if (_acl_granted(p_sid, old_dacl, p_mask)) {
		LocalFree(descriptor);
		return true;
	}

	EXPLICIT_ACCESSW access = {};
	access.grfAccessPermissions = p_mask;
	access.grfAccessMode = GRANT_ACCESS;
	access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
	access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
	access.Trustee.TrusteeType = TRUSTEE_IS_USER;
	access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(p_sid);

	PACL new_dacl = nullptr;
	status = SetEntriesInAclW(1, &access, old_dacl, &new_dacl);
	if (status == ERROR_SUCCESS) {
		status = SetNamedSecurityInfoW(const_cast<LPWSTR>(wide.c_str()), SE_FILE_OBJECT,
				DACL_SECURITY_INFORMATION, nullptr, nullptr, new_dacl, nullptr);
	}
	if (new_dacl != nullptr) {
		LocalFree(new_dacl);
	}
	LocalFree(descriptor);
	if (status != ERROR_SUCCESS) {
		_set_win32_error(r_error, "SetNamedSecurityInfoW", status);
		return false;
	}
	return true;
}

void _revoke_sid(const String &p_path, PSID p_sid) {
	const std::wstring wide = _wide(p_path);
	PACL old_dacl = nullptr;
	PSECURITY_DESCRIPTOR descriptor = nullptr;
	DWORD status = GetNamedSecurityInfoW(const_cast<LPWSTR>(wide.c_str()), SE_FILE_OBJECT,
			DACL_SECURITY_INFORMATION, nullptr, nullptr, &old_dacl, nullptr, &descriptor);
	if (status != ERROR_SUCCESS) {
		return;
	}
	EXPLICIT_ACCESSW access = {};
	access.grfAccessPermissions = 0;
	access.grfAccessMode = REVOKE_ACCESS;
	access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
	access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
	access.Trustee.TrusteeType = TRUSTEE_IS_USER;
	access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(p_sid);

	PACL new_dacl = nullptr;
	if (SetEntriesInAclW(1, &access, old_dacl, &new_dacl) == ERROR_SUCCESS) {
		SetNamedSecurityInfoW(const_cast<LPWSTR>(wide.c_str()), SE_FILE_OBJECT,
				DACL_SECURITY_INFORMATION, nullptr, nullptr, new_dacl, nullptr);
		LocalFree(new_dacl);
	}
	LocalFree(descriptor);
}

String _user_temp_root() {
	WCHAR buffer[MAX_PATH + 1];
	const DWORD length = GetTempPathW(MAX_PATH + 1, buffer);
	if (length == 0) {
		return "C:/Windows/Temp";
	}
	String root = _from_wide(buffer);
	root = root.replace("\\", "/").simplify_path();
	while (root.ends_with("/")) {
		root = root.substr(0, root.length() - 1);
	}
	return root;
}

String _unique_suffix() {
	static uint32_t counter = 0;
	counter++;
	return itos((int64_t)GetCurrentProcessId()) + "_" +
			itos((int64_t)Time::get_singleton()->get_ticks_usec()) + "_" +
			itos((int64_t)counter);
}

void _remove_tree(const String &p_path) {
	Ref<DirAccess> da = DirAccess::open(p_path);
	if (da.is_null()) {
		DirAccess::remove_absolute(p_path);
		return;
	}
	da->list_dir_begin();
	String entry = da->get_next();
	while (!entry.is_empty()) {
		if (entry != "." && entry != "..") {
			const String child = p_path.path_join(entry);
			if (da->current_is_dir() && !da->is_link(child)) {
				_remove_tree(child);
			} else {
				da->remove(entry);
			}
		}
		entry = da->get_next();
	}
	da->list_dir_end();
	DirAccess::remove_absolute(p_path);
}

std::wstring _quote_arg(const std::wstring &p_arg) {
	if (!p_arg.empty() && p_arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
		return p_arg;
	}
	std::wstring out = L"\"";
	int backslashes = 0;
	for (const wchar_t c : p_arg) {
		if (c == L'\\') {
			backslashes++;
		} else if (c == L'"') {
			out.append((size_t)backslashes * 2 + 1, L'\\');
			out.push_back(L'"');
			backslashes = 0;
		} else {
			out.append((size_t)backslashes, L'\\');
			backslashes = 0;
			out.push_back(c);
		}
	}
	out.append((size_t)backslashes * 2, L'\\');
	out.push_back(L'"');
	return out;
}

bool _file_identity(const String &p_path, DWORD &r_volume, DWORD64 &r_index) {
	const std::wstring wide = _wide(p_path);
	HANDLE handle = CreateFileW(wide.c_str(), 0,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return false;
	}
	BY_HANDLE_FILE_INFORMATION info;
	const BOOL ok = GetFileInformationByHandle(handle, &info);
	CloseHandle(handle);
	if (!ok) {
		return false;
	}
	r_volume = info.dwVolumeSerialNumber;
	r_index = (DWORD64(info.nFileIndexHigh) << 32) | DWORD64(info.nFileIndexLow);
	return true;
}

} // namespace

int sandbox_file_link_count(const String &p_path) {
	const std::wstring wide = _wide(p_path);
	HANDLE handle = CreateFileW(wide.c_str(), 0,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		// A missing file is a new write target, not an aliased one.
		return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? 0 : -1;
	}
	BY_HANDLE_FILE_INFORMATION info;
	const BOOL ok = GetFileInformationByHandle(handle, &info);
	CloseHandle(handle);
	if (!ok) {
		return -1;
	}
	return int(info.nNumberOfLinks);
}

SandboxCaps sandbox_caps() {
	SandboxCaps caps;
	caps.available = true;
	caps.enforcement = SANDBOX_ENFORCEMENT_PARTIAL;
	caps.backend = "windows-appcontainer";
	caps.reason = "AppContainer capability SID governs file access; hard links, delegated paths and files labeled by other tools remain outside it";
	return caps;
}

bool sandbox_create_temp(const SandboxPolicy &p_policy, SandboxTemp &r_temp, String &r_error) {
	const String root = _user_temp_root().path_join("agent-sandbox-" + _unique_suffix());
	if (DirAccess::make_dir_recursive_absolute(root) != OK) {
		r_error = "could not create the private staging directory " + root;
		return false;
	}
	r_temp.path = root;
	r_temp.sid = String();

	if (!p_policy.is_confined()) {
		return true;
	}

	String canonical_root;
	String ignored;
	if (!_canonical_name(p_policy.workspace_root, canonical_root, ignored)) {
		canonical_root = p_policy.workspace_root.simplify_path();
	}
	String sid_text;
	PSID sid = _derive_appcontainer_sid("godot-agent-sandbox-" + _sandbox_key(canonical_root),
			sid_text, r_error);
	if (sid == nullptr) {
		_remove_tree(root);
		r_temp.path = String();
		return false;
	}
	const bool granted = _grant_sid(root, sid, FILE_ALL_ACCESS, r_error);
	FreeSid(sid);
	if (!granted) {
		_remove_tree(root);
		r_temp.path = String();
		return false;
	}
	r_temp.sid = sid_text;
	return true;
}

void sandbox_release_temp(SandboxTemp &r_temp) {
	if (r_temp.path.is_empty()) {
		return;
	}
	if (!r_temp.sid.is_empty()) {
		PSID sid = nullptr;
		String ignored;
		if (_sid_from_text(r_temp.sid, &sid, ignored)) {
			_revoke_sid(r_temp.path, sid);
			LocalFree(sid);
		}
	}
	_remove_tree(r_temp.path);
	r_temp.path = String();
	r_temp.sid = String();
}

Error sandbox_spawn(const SandboxPolicy &p_policy, const SandboxTemp &p_temp,
		const String &p_executable, const List<String> &p_args, const String &p_working_dir,
		SandboxProcess &r_process, String &r_code, String &r_message, bool p_raw_arg) {
	r_code = String();
	r_message = String();
	r_process.close();

	if (p_executable.is_empty()) {
		r_code = "process_failed";
		r_message = "empty executable path";
		return ERR_INVALID_PARAMETER;
	}

	String canonical_root;
	String ignored;
	if (!_canonical_name(p_policy.workspace_root, canonical_root, ignored)) {
		canonical_root = p_policy.workspace_root.simplify_path();
	}

	std::wstring exe_wide = _wide(p_executable);
	if (exe_wide.find_first_of(L"\\/") == std::wstring::npos) {
		WCHAR resolved[MAX_PATH + 1];
		const DWORD found = SearchPathW(nullptr, exe_wide.c_str(), L".exe", MAX_PATH + 1, resolved, nullptr);
		if (found > 0) {
			exe_wide = resolved;
		}
	}
	std::wstring command = _quote_arg(exe_wide);
	for (const String &arg : p_args) {
		command += L" ";
		command += p_raw_arg ? _wide(arg) : _quote_arg(_wide(arg));
	}

	String cwd = p_working_dir;
	if (cwd.is_empty()) {
		cwd = canonical_root;
	}
	const std::wstring cwd_wide = _wide(cwd);

	STARTUPINFOEXW startup;
	ZeroMemory(&startup, sizeof(startup));
	startup.StartupInfo.cb = sizeof(startup);
	startup.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
	startup.StartupInfo.wShowWindow = SW_HIDE;

	PSID package_sid = nullptr;
	std::vector<BYTE> attribute_buffer;

	if (p_policy.is_confined()) {
		String sid_text;
		String sid_error;
		package_sid = _derive_appcontainer_sid("godot-agent-sandbox-" + _sandbox_key(canonical_root),
				sid_text, sid_error);
		if (package_sid == nullptr) {
			r_code = "sandbox_preparation_failed";
			r_message = sid_error;
			return ERR_CANT_CREATE;
		}

		// read_only still grants read+execute on the workspace, otherwise the
		// confined process could not even read the plugin it was asked to run.
		// Writes stay out of the mask so they are denied.
		const ACCESS_MASK mask = p_policy.mode == SANDBOX_MODE_WORKSPACE_WRITE
				? FILE_ALL_ACCESS
				: (FILE_GENERIC_READ | FILE_GENERIC_EXECUTE);
		// Revoke first: a previous run may have left a wider ACE from another
		// mode on the same workspace, and _grant_sid treats an existing ACE as
		// already sufficient. Re-granting from scratch keeps the mask honest.
		_revoke_sid(canonical_root, package_sid);
		if (!_grant_sid(canonical_root, package_sid, mask, sid_error)) {
			FreeSid(package_sid);
			r_code = "sandbox_preparation_failed";
			r_message = "could not grant the workspace capability: " + sid_error;
			return ERR_CANT_CREATE;
		}
		// The launched tool and the DLLs beside it must be reachable inside the
		// container. A standard-user interpreter lives under a profile directory
		// the package SID does not own, and loading its runtime would otherwise
		// fail with STATUS_DLL_NOT_FOUND.
		const String exe_dir = _from_wide(exe_wide.c_str()).get_base_dir();
		if (!exe_dir.is_empty()) {
			String exe_error;
			_grant_sid(exe_dir, package_sid, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, exe_error);
		}

		if (p_policy.mode == SANDBOX_MODE_WORKSPACE_WRITE) {
			for (int i = 0; i < p_policy.additional_writable_roots.size(); i++) {
				String root_error;
				_revoke_sid(p_policy.additional_writable_roots[i], package_sid);
				if (!_grant_sid(p_policy.additional_writable_roots[i], package_sid, FILE_ALL_ACCESS, root_error)) {
					FreeSid(package_sid);
					r_code = "sandbox_preparation_failed";
					r_message = root_error;
					return ERR_CANT_CREATE;
				}
			}
		}
	}

	PROCESS_INFORMATION process_info;
	ZeroMemory(&process_info, sizeof(process_info));

	std::vector<wchar_t> environment = _build_environment(cwd_wide);

	BOOL started = FALSE;
	DWORD spawn_error = 0;
	if (package_sid != nullptr) {
		SIZE_T attribute_size = 0;
		InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
		attribute_buffer.resize(attribute_size);
		LPPROC_THREAD_ATTRIBUTE_LIST attribute_list =
				reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_buffer.data());
		InitializeProcThreadAttributeList(attribute_list, 1, 0, &attribute_size);

		SECURITY_CAPABILITIES capabilities;
		ZeroMemory(&capabilities, sizeof(capabilities));
		capabilities.AppContainerSid = package_sid;
		UpdateProcThreadAttribute(attribute_list, 0,
				PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES_VALUE,
				&capabilities, sizeof(capabilities), nullptr, nullptr);

		startup.lpAttributeList = attribute_list;
		started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
				EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, environment.data(), cwd_wide.c_str(),
				&startup.StartupInfo, &process_info);
		// Read the error before the cleanup calls below clobber the thread's
		// last-error slot, which otherwise reports a bogus FILE_NOT_FOUND.
		spawn_error = started ? 0 : GetLastError();

		DeleteProcThreadAttributeList(attribute_list);
		attribute_buffer.resize(0);
	} else {
		started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
				CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, environment.data(), cwd_wide.c_str(), &startup.StartupInfo, &process_info);
		spawn_error = started ? 0 : GetLastError();
	}

	if (package_sid != nullptr) {
		FreeSid(package_sid);
	}

	if (!started) {
		const DWORD error = spawn_error;
		if (p_policy.is_confined()) {
			r_code = "sandbox_unavailable";
			r_message = "the confined process could not be created (Win32 error " + itos((int64_t)error) +
					"); refusing to run the command unconfined";
		} else {
			r_code = "process_failed";
			r_message = "could not create the plugin process (Win32 error " + itos((int64_t)error) +
					"; cmd=" + _from_wide(command.c_str()) + ")";
		}
		return ERR_CANT_FORK;
	}

	HANDLE job = CreateJobObjectW(nullptr, nullptr);
	if (job != nullptr) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
		ZeroMemory(&limits, sizeof(limits));
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
		if (!AssignProcessToJobObject(job, process_info.hProcess)) {
			CloseHandle(job);
			job = nullptr;
		}
	}

	CloseHandle(process_info.hThread);

	r_process.process_handle = process_info.hProcess;
	r_process.job_handle = job;
	r_process.pid = (int64_t)process_info.dwProcessId;
	r_process.enforcement = p_policy.is_confined() ? SANDBOX_ENFORCEMENT_PARTIAL : SANDBOX_ENFORCEMENT_NONE;
	return OK;
}

bool SandboxProcess::is_running() const {
	if (process_handle == nullptr) {
		return false;
	}
	return WaitForSingleObject(static_cast<HANDLE>(process_handle), 0) == WAIT_TIMEOUT;
}

int SandboxProcess::exit_code() const {
	if (process_handle == nullptr) {
		return -1;
	}
	DWORD code = 0;
	if (!GetExitCodeProcess(static_cast<HANDLE>(process_handle), &code)) {
		return -1;
	}
	return (int)code;
}

void SandboxProcess::kill() {
	if (job_handle != nullptr) {
		if (TerminateJobObject(static_cast<HANDLE>(job_handle), 1)) {
			return;
		}
	}
	if (process_handle != nullptr) {
		TerminateProcess(static_cast<HANDLE>(process_handle), 1);
	}
}

void SandboxProcess::close() {
	if (job_handle != nullptr) {
		CloseHandle(static_cast<HANDLE>(job_handle));
		job_handle = nullptr;
	}
	if (process_handle != nullptr) {
		CloseHandle(static_cast<HANDLE>(process_handle));
		process_handle = nullptr;
	}
	pid = 0;
}

bool sandbox_win32_path_identity_within(const String &p_path, const String &p_root) {
	DWORD root_volume = 0;
	DWORD64 root_index = 0;
	if (!_file_identity(p_root, root_volume, root_index)) {
		return false;
	}
	String current = p_path.simplify_path().replace("\\", "/");
	for (int i = 0; i < 64; i++) {
		DWORD volume = 0;
		DWORD64 index = 0;
		if (_file_identity(current, volume, index)) {
			if (volume == root_volume && index == root_index) {
				return true;
			}
		}
		const String parent = current.get_base_dir().simplify_path();
		if (parent.is_empty() || parent == current) {
			break;
		}
		current = parent;
	}
	return false;
}

} // namespace agent

#endif // WINDOWS_ENABLED

#include "updater/system.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <winhttp.h>

#include <cstdio>
#include <format>
#include <fstream>
#include <system_error>

namespace gmx::updater
{
	namespace
	{
		std::wstring Wide(std::string_view text)
		{
			if (text.empty())
				return {};
			int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			std::wstring wide(static_cast<std::size_t>(size), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
			return wide;
		}

		std::string Narrow(std::wstring_view text)
		{
			if (text.empty())
				return {};
			int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
			std::string narrow(static_cast<std::size_t>(size), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), size, nullptr, nullptr);
			return narrow;
		}

		std::string LastError()
		{
			return std::system_category().message(static_cast<int>(GetLastError()));
		}

		struct Handle
		{
			HINTERNET handle = nullptr;
			~Handle()
			{
				if (handle)
					WinHttpCloseHandle(handle);
			}
		};

		std::optional<std::filesystem::path> RegistryPath(HKEY key, const wchar_t* subKey, const wchar_t* value)
		{
			wchar_t buffer[MAX_PATH * 2];
			DWORD size = sizeof(buffer);
			if (RegGetValueW(key, subKey, value, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
				return std::nullopt;
			return std::filesystem::path(buffer);
		}
	}

	namespace
	{
		constexpr int TextMargin = 4;

		class EditBox final : public TextBox
		{
		public:
			EditBox(HWND parent, const std::string& text)
			{
				RECT area{};
				GetClientRect(parent, &area);
				// Derma's font
				font_ = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
					DEFAULT_PITCH | FF_DONTCARE, L"Tahoma");
				edit_ = CreateWindowExW(0, L"EDIT", Wide(text).c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, TextMargin, 0, 0, 0, parent, nullptr,
					GetModuleHandleW(nullptr), nullptr);
				if (!edit_)
					return;
				SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
				// in the middle: an edit control has its text at its top
				HDC dc = GetDC(edit_);
				auto* before = SelectObject(dc, font_);
				TEXTMETRICW metrics{};
				GetTextMetricsW(dc, &metrics);
				SelectObject(dc, before);
				ReleaseDC(edit_, dc);
				const int height = metrics.tmHeight + 1;
				MoveWindow(edit_, TextMargin, (area.bottom - height) / 2, area.right - 2 * TextMargin, height, TRUE);
				SetWindowSubclass(edit_, &Keys, 0, 0);
				SetWindowSubclass(parent, &Behind, 0, reinterpret_cast<DWORD_PTR>(edit_));
				parent_ = parent;
				SetText(text);
			}
			~EditBox() override
			{
				if (IsWindow(parent_))
					RemoveWindowSubclass(parent_, &Behind, 0);
				if (IsWindow(edit_))
					DestroyWindow(edit_);
				DeleteObject(font_);
			}

			bool Made() const { return edit_ != nullptr; }

			std::string Text() const override
			{
				std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(edit_)) + 1, L'\0');
				text.resize(static_cast<std::size_t>(GetWindowTextW(edit_, text.data(), static_cast<int>(text.size()))));
				return Narrow(text);
			}

			void SetText(const std::string& text) override
			{
				auto wide = Wide(text);
				SetWindowTextW(edit_, wide.c_str());
				// the folder's own name is at the end
				SendMessageW(edit_, EM_SETSEL, wide.size(), static_cast<LPARAM>(wide.size()));
			}

		private:
			/// Ctrl+A isn't an edit control's own on every Windows
			static LRESULT CALLBACK Keys(HWND window, UINT message, WPARAM wide, LPARAM lengthy, UINT_PTR, DWORD_PTR)
			{
				constexpr WPARAM ControlA = 1;
				if (message == WM_CHAR && wide == ControlA)
				{
					SendMessageW(window, EM_SETSEL, 0, -1);
					return 0;
				}
				return DefSubclassProc(window, message, wide, lengthy);
			}

			/// The library draws over what's in its windows: the edit control goes on top again
			static LRESULT CALLBACK Behind(HWND window, UINT message, WPARAM wide, LPARAM lengthy, UINT_PTR, DWORD_PTR edit)
			{
				const LRESULT result = DefSubclassProc(window, message, wide, lengthy);
				if (message == WM_PAINT)
					RedrawWindow(reinterpret_cast<HWND>(edit), nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
				return result;
			}

			HWND parent_ = nullptr;
			HWND edit_ = nullptr;
			HFONT font_ = nullptr;
		};

		template <class T>
		struct Released
		{
			T* pointer = nullptr;
			~Released()
			{
				if (pointer)
					pointer->Release();
			}
		};
	}

	std::unique_ptr<TextBox> MakeTextBox(void* window, const std::string& text)
	{
		auto box = std::make_unique<EditBox>(static_cast<HWND>(window), text);
		if (!box->Made())
			return nullptr;
		return box;
	}

	bool HasFolderPicker()
	{
		return true;
	}

	std::optional<std::filesystem::path> ChooseFolder(void* owner, const std::string& title, const std::filesystem::path& start)
	{
		const bool initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
		std::optional<std::filesystem::path> chosen;
		{
			Released<IFileOpenDialog> dialog;
			if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog.pointer))))
			{
				FILEOPENDIALOGOPTIONS options = 0;
				dialog.pointer->GetOptions(&options);
				dialog.pointer->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
				dialog.pointer->SetTitle(Wide(title).c_str());
				Released<IShellItem> folder;
				if (!start.empty() && SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder.pointer))))
					dialog.pointer->SetFolder(folder.pointer);
				Released<IShellItem> result;
				PWSTR path = nullptr;
				if (SUCCEEDED(dialog.pointer->Show(static_cast<HWND>(owner))) && SUCCEEDED(dialog.pointer->GetResult(&result.pointer)) &&
					SUCCEEDED(result.pointer->GetDisplayName(SIGDN_FILESYSPATH, &path)))
				{
					chosen = std::filesystem::path(path);
					CoTaskMemFree(path);
				}
			}
		}
		if (initialized)
			CoUninitialize();
		return chosen;
	}

	void Initialize(int, char**)
	{
	}

	std::vector<std::string> Arguments()
	{
		int count = 0;
		auto** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
		std::vector<std::string> result;
		for (int i = 1; arguments && i < count; ++i)
			result.push_back(Narrow(arguments[i]));
		if (arguments)
			LocalFree(arguments);
		return result;
	}

	std::filesystem::path RunningExe()
	{
		std::wstring path(MAX_PATH, L'\0');
		for (;;)
		{
			auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
			if (length < path.size())
			{
				path.resize(length);
				return path;
			}
			path.resize(path.size() * 2);
		}
	}

	std::optional<std::string> Environment(const char* name)
	{
		auto wideName = Wide(name);
		auto size = GetEnvironmentVariableW(wideName.c_str(), nullptr, 0);
		if (size == 0)
			return std::nullopt;
		std::wstring value(size, L'\0');
		auto length = GetEnvironmentVariableW(wideName.c_str(), value.data(), size);
		value.resize(length);
		return Narrow(value);
	}

	bool CanShowWindow()
	{
		return true;
	}

	void UseConsole()
	{
		// already going to a file or a pipe
		auto* output = GetStdHandle(STD_OUTPUT_HANDLE);
		if (output && output != INVALID_HANDLE_VALUE && GetFileType(output) != FILE_TYPE_UNKNOWN)
			return;
		if (!AttachConsole(ATTACH_PARENT_PROCESS))
			return;
		FILE* stream = nullptr;
		freopen_s(&stream, "CONOUT$", "w", stdout);
		freopen_s(&stream, "CONOUT$", "w", stderr);
		freopen_s(&stream, "CONIN$", "r", stdin);
	}

	bool WaitForExit(std::uint64_t pid, std::chrono::seconds timeout)
	{
		auto* process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
		if (!process)
			return true;
		auto waited = WaitForSingleObject(process, static_cast<DWORD>(std::chrono::milliseconds(timeout).count()));
		CloseHandle(process);
		return waited == WAIT_OBJECT_0;
	}

	std::expected<void, std::string> StartAgain(const update::Request& request)
	{
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		PROCESS_INFORMATION process{};
		auto commandLine = Wide(request.commandLine);
		auto directory = request.directory.wstring();
		if (!CreateProcessW(request.exe.c_str(), commandLine.empty() ? nullptr : commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
				directory.empty() ? nullptr : directory.c_str(), &startup, &process))
			return std::unexpected(std::format("can't start {}: {}", TextFromPath(request.exe), LastError()));
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		return {};
	}

	std::expected<void, std::string> Download(const std::string& url, const std::filesystem::path& to,
		const std::function<void(std::uint64_t got, std::uint64_t total)>& progress)
	{
		auto wideUrl = Wide(url);
		wchar_t host[256];
		wchar_t path[4096];
		wchar_t extra[2048];
		URL_COMPONENTS parts{};
		parts.dwStructSize = sizeof(parts);
		parts.lpszHostName = host;
		parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
		parts.lpszUrlPath = path;
		parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
		parts.lpszExtraInfo = extra;
		parts.dwExtraInfoLength = static_cast<DWORD>(std::size(extra));
		if (!WinHttpCrackUrl(wideUrl.c_str(), 0, 0, &parts))
			return std::unexpected(std::format("bad address {}", url));
		std::wstring object = std::wstring(path, parts.dwUrlPathLength) + std::wstring(extra, parts.dwExtraInfoLength);

		Handle session{WinHttpOpen(L"GMX updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
		if (!session.handle)
			return std::unexpected(std::format("no internet: {}", LastError()));
		Handle connection{WinHttpConnect(session.handle, std::wstring(host, parts.dwHostNameLength).c_str(), parts.nPort, 0)};
		if (!connection.handle)
			return std::unexpected(std::format("can't reach {}: {}", url, LastError()));
		Handle request{WinHttpOpenRequest(connection.handle, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
			parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)};
		if (!request.handle || !WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
			!WinHttpReceiveResponse(request.handle, nullptr))
			return std::unexpected(std::format("can't download {}: {}", url, LastError()));

		DWORD status = 0;
		DWORD size = sizeof(status);
		WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
			WINHTTP_NO_HEADER_INDEX);
		if (status != 200)
			return std::unexpected(std::format("can't download {}: the server answered {}", url, status));
		wchar_t lengthText[32] = {};
		DWORD lengthSize = sizeof(lengthText);
		std::uint64_t total = 0;
		if (WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lengthText, &lengthSize,
				WINHTTP_NO_HEADER_INDEX))
			total = std::wcstoull(lengthText, nullptr, 10);

		auto part = to;
		part += ".part";
		{
			std::ofstream file(part, std::ios::binary | std::ios::trunc);
			if (!file)
				return std::unexpected(std::format("can't write {}", TextFromPath(part)));
			std::uint64_t got = 0;
			std::vector<char> buffer(1 << 16);
			for (;;)
			{
				DWORD read = 0;
				if (!WinHttpReadData(request.handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read))
					return std::unexpected(std::format("the download stopped: {}", LastError()));
				if (read == 0)
					break;
				file.write(buffer.data(), read);
				got += read;
				if (progress)
					progress(got, total);
			}
			if (!file)
				return std::unexpected(std::format("can't write {}", TextFromPath(part)));
			if (total && got != total)
				return std::unexpected("the download ended early");
		}
		std::error_code error;
		std::filesystem::rename(part, to, error);
		if (error)
			return std::unexpected(std::format("can't write {}: {}", TextFromPath(to), error.message()));
		return {};
	}

	std::vector<std::filesystem::path> SteamRoots()
	{
		std::vector<std::filesystem::path> roots;
		if (auto path = RegistryPath(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"))
			roots.push_back(*path);
		if (auto path = RegistryPath(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"))
			roots.push_back(*path);
		return roots;
	}
}

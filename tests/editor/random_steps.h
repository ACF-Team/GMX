#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csetjmp>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

// Random use as a list of steps, each a line of text that means the same whatever steps came before it. One that goes wrong is
// made shorter until every step in it is needed

namespace gmx::editor::steps
{
	using Steps = std::vector<std::string>;

	/// The same numbers from a seed with every compiler
	class Dice
	{
	public:
		explicit Dice(std::uint64_t seed) : engine_(seed) {}

		std::uint64_t Below(std::uint64_t count) { return count ? engine_() % count : 0; }
		bool Chance(double part) { return Between(0.0, 1.0) < part; }
		double Between(double low, double high) { return low + (high - low) * (static_cast<double>(engine_() >> 11) * 0x1.0p-53); }
		template <class List>
		const auto& Of(const List& list)
		{
			return list[static_cast<std::size_t>(Below(std::size(list)))];
		}

	private:
		std::mt19937_64 engine_;
	};

	/// What's wrong, its kind before a colon
	struct Wrong : std::runtime_error
	{
		using std::runtime_error::runtime_error;
	};
	inline std::string_view KindOf(std::string_view wrong) { return wrong.substr(0, wrong.find(':')); }
	/// Without its numbers
	inline std::string Bare(std::string wrong)
	{
		std::erase_if(wrong, [](char c) { return (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+'; });
		return wrong;
	}

	/// A step's words
	class Words
	{
	public:
		explicit Words(std::string_view text)
		{
			while (!text.empty())
			{
				const auto end = std::min(text.find(' '), text.size());
				if (end)
					words_.emplace_back(text.substr(0, end));
				text.remove_prefix(std::min(end + 1, text.size()));
			}
		}

		/// Empty past the last one
		std::string At(std::size_t i) const { return i < words_.size() ? words_[i] : std::string(); }
		double Number(std::size_t i) const { return std::strtod(At(i).c_str(), nullptr); }
		std::size_t Count(std::size_t i) const { return static_cast<std::size_t>(std::strtoull(At(i).c_str(), nullptr, 10)); }
		bool Has(std::string_view word) const { return std::ranges::find(words_, word) != words_.end(); }
		std::size_t Size() const { return words_.size(); }
		/// From a word to the end
		std::string From(std::size_t i) const
		{
			std::string text;
			for (; i < words_.size(); ++i)
				text += (text.empty() ? "" : " ") + words_[i];
			return text;
		}

	private:
		std::vector<std::string> words_;
	};

	inline std::string NumberWord(double value)
	{
		char text[40];
		// short ones when that's all of it
		for (const int digits : {6, 17})
		{
			std::snprintf(text, sizeof(text), "%.*g", digits, value);
			if (std::strtod(text, nullptr) == value)
				break;
		}
		return text;
	}

	/// Any text as one word
	inline std::string TextWord(std::string_view text)
	{
		std::string word = "'";
		for (const char c : text)
		{
			if (c > ' ' && c < 127 && c != '%')
				word += c;
			else
			{
				char code[4];
				std::snprintf(code, sizeof(code), "%%%02X", static_cast<unsigned>(static_cast<unsigned char>(c)));
				word += code;
			}
		}
		return word;
	}
	inline std::string TextOfWord(std::string_view word)
	{
		std::string text;
		for (std::size_t i = 1; i < word.size(); ++i)
		{
			if (word[i] != '%' || i + 2 >= word.size())
			{
				text += word[i];
				continue;
			}
			text += static_cast<char>(std::strtoul(std::string(word.substr(i + 1, 2)).c_str(), nullptr, 16));
			i += 2;
		}
		return text;
	}

	namespace detail
	{
		/// What's printed when it can't go on
		inline std::atomic<const Steps*> going = nullptr;
		inline std::atomic<const char*> title = "";
		inline std::atomic<std::int64_t> since = 0;
		inline std::atomic<bool> guarding = false;

		inline std::int64_t Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

		[[noreturn]] inline void GiveUp(const char* why)
		{
			std::printf("%s, %s\n", why, title.load());
			if (const auto* steps = going.load())
			{
				for (const auto& step : *steps)
					std::printf("%s\n", step.c_str());
			}
			std::fflush(stdout);
			std::_Exit(3);
		}

#ifdef _WIN32
		inline DWORD thread = 0;
		constexpr DWORD Aborted = 0xE0AB0047;

		inline void OnSignal(int)
		{
			if (!guarding || GetCurrentThreadId() != thread)
				GiveUp("aborted");
			std::signal(SIGABRT, OnSignal);
			RaiseException(Aborted, 0, 0, nullptr);
		}

		inline LONG WINAPI OnCrash(EXCEPTION_POINTERS*) { GiveUp("crashed"); }

		inline int Catches(DWORD code) { return code == 0xE06D7363 || code == EXCEPTION_BREAKPOINT ? EXCEPTION_CONTINUE_SEARCH : EXCEPTION_EXECUTE_HANDLER; }

		/// 0, or what stopped it
		inline unsigned Try(void (*fn)(void*), void* with)
		{
			__try
			{
				fn(with);
				return 0;
			}
			__except (Catches(GetExceptionCode()))
			{
				const unsigned code = GetExceptionCode();
				if (code == EXCEPTION_STACK_OVERFLOW)
					_resetstkoflw();
				return code;
			}
		}
#else
		inline sigjmp_buf back;
		inline std::thread::id thread;

		inline void OnSignal(int which)
		{
			if (!guarding || std::this_thread::get_id() != thread)
				GiveUp("crashed");
			siglongjmp(back, which);
		}

		inline unsigned Try(void (*fn)(void*), void* with)
		{
			if (const int which = sigsetjmp(back, 1))
				return static_cast<unsigned>(which);
			fn(with);
			return 0;
		}
#endif
	}

	/// Crashes are caught while there's one, and a step that never ends stops the program with its steps printed
	class Guard
	{
	public:
		explicit Guard(int seconds = 60)
		{
			std::signal(SIGABRT, detail::OnSignal);
#ifdef _WIN32
			_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
			detail::thread = GetCurrentThreadId();
			before_ = SetUnhandledExceptionFilter(detail::OnCrash);
#else
			detail::thread = std::this_thread::get_id();
			for (const int which : {SIGSEGV, SIGFPE, SIGBUS, SIGILL})
				std::signal(which, detail::OnSignal);
#endif
			watch_ = std::jthread([seconds](std::stop_token stop) {
				while (!stop.stop_requested())
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(50));
					if (detail::guarding && detail::Now() - detail::since > seconds * 1000)
						detail::GiveUp("stuck");
				}
			});
		}
		~Guard()
		{
			std::signal(SIGABRT, SIG_DFL);
#ifdef _WIN32
			SetUnhandledExceptionFilter(before_);
#else
			for (const int which : {SIGSEGV, SIGFPE, SIGBUS, SIGILL})
				std::signal(which, SIG_DFL);
#endif
		}
		Guard(const Guard&) = delete;
		Guard& operator=(const Guard&) = delete;

		/// Empty when it went well
		template <class Fn>
		std::string Run(Fn&& fn)
		{
			struct With
			{
				Fn& fn;
				std::string wrong;
			} with{fn, {}};
			detail::since = detail::Now();
			detail::guarding = true;
			const unsigned code = detail::Try([](void* all) {
				auto& own = *static_cast<With*>(all);
				try
				{
					own.fn();
				}
				catch (const Wrong& error)
				{
					own.wrong = error.what();
				}
				catch (const std::exception& error)
				{
					own.wrong = std::string("exception: ") + error.what();
				}
			}, &with);
			detail::guarding = false;
			if (!code)
				return with.wrong;
			char text[40];
			std::snprintf(text, sizeof(text), "crash: %x", code);
			return text;
		}

	private:
		std::jthread watch_;
#ifdef _WIN32
		LPTOP_LEVEL_EXCEPTION_FILTER before_ = nullptr;
#endif
	};

	struct Failure
	{
		/// The step it came at
		std::size_t at = 0;
		std::string wrong;
	};
	/// Does all of them from the start. None when nothing's wrong
	using Play = std::function<std::optional<Failure>(const Steps&)>;

	/// As few steps with as plain numbers as there can be that go wrong the same way
	inline Steps Shrink(Steps list, Failure& failure, const Play& play, double seconds)
	{
		const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
		const auto late = [&] { return std::chrono::steady_clock::now() > until; };
		const auto take = [&](Steps shorter, bool exactly = false) {
			const auto found = play(shorter);
			if (!found || KindOf(found->wrong) != KindOf(failure.wrong) || (exactly && Bare(found->wrong) != Bare(failure.wrong)))
				return false;
			failure = *found;
			shorter.resize(found->at + 1);
			list = std::move(shorter);
			return true;
		};
		list.resize(std::min(list.size(), failure.at + 1));
		for (std::size_t some = std::max<std::size_t>(1, list.size() / 2); !late();)
		{
			bool any = false;
			// the first one opens a map
			for (std::size_t at = list.size(); at > 1 && !late();)
			{
				const auto from = at > some + 1 ? at - some : 1;
				Steps shorter = list;
				shorter.erase(shorter.begin() + static_cast<std::ptrdiff_t>(from), shorter.begin() + static_cast<std::ptrdiff_t>(std::min(at, shorter.size())));
				any = take(std::move(shorter)) || any;
				at = std::min(from, list.size());
			}
			if (some == 1 && !any)
				break;
			some = std::max<std::size_t>(1, some / 2);
		}
		for (std::size_t i = 1; i < list.size() && !late(); ++i)
		{
			const Words words(list[i]);
			for (std::size_t w = 1; w < words.Size() && !late(); ++w)
			{
				const auto word = words.At(w);
				char* end = nullptr;
				const double value = std::strtod(word.c_str(), &end);
				if (*end || word.empty())
					continue;
				for (const double plain : {0.0, 1.0, std::round(value / 100.0) * 100.0, std::round(value)})
				{
					if (NumberWord(plain).size() >= word.size())
						continue;
					Steps plainer = list;
					const Words now(list[i]);
					std::string step;
					for (std::size_t k = 0; k < now.Size(); ++k)
						step += (k ? " " : "") + (k == w ? NumberWord(plain) : now.At(k));
					plainer[i] = std::move(step);
					if (take(std::move(plainer), true) || i >= list.size())
						break;
				}
				if (i >= list.size())
					break;
			}
		}
		return list;
	}

	/// Empty for one that isn't set
	inline std::string TextFrom(const char* variable)
	{
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
		const char* text = std::getenv(variable);
#ifdef _MSC_VER
#pragma warning(pop)
#endif
		return text ? text : "";
	}
	inline double NumberFrom(const char* variable, double otherwise)
	{
		const auto text = TextFrom(variable);
		return text.empty() ? otherwise : std::strtod(text.c_str(), nullptr);
	}

	/// Whether one of the texts in GMX_EDITOR_FUZZ_IGNORE is in it
	inline bool Ignored(std::string_view wrong)
	{
		static const auto texts = TextFrom("GMX_EDITOR_FUZZ_IGNORE");
		for (std::size_t at = 0; at < texts.size();)
		{
			const auto end = std::min(texts.find(',', at), texts.size());
			if (end > at && wrong.contains(std::string_view(texts).substr(at, end - at)))
				return true;
			at = end + 1;
		}
		return false;
	}
}

#include "editor/fgd.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <iterator>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		constexpr std::pair<FgdType, std::string_view> TypeNames[] = {{FgdType::String, "string"}, {FgdType::Integer, "integer"}, {FgdType::Float, "float"}, {FgdType::Choices, "choices"},
			{FgdType::Flags, "flags"}, {FgdType::Color255, "color255"}, {FgdType::Color1, "color1"}, {FgdType::Vector, "vector"}, {FgdType::Angle, "angle"},
			{FgdType::AngleNegativePitch, "angle_negative_pitch"}, {FgdType::Origin, "origin"}, {FgdType::Axis, "axis"}, {FgdType::VecLine, "vecline"}, {FgdType::Side, "side"},
			{FgdType::SideList, "sidelist"}, {FgdType::TargetSource, "target_source"}, {FgdType::TargetDestination, "target_destination"},
			{FgdType::TargetNameOrClass, "target_name_or_class"}, {FgdType::NpcClass, "npcclass"}, {FgdType::FilterClass, "filterclass"},
			{FgdType::PointEntityClass, "pointentityclass"}, {FgdType::NodeDest, "node_dest"}, {FgdType::Sound, "sound"}, {FgdType::Studio, "studio"}, {FgdType::Sprite, "sprite"},
			{FgdType::Decal, "decal"}, {FgdType::Material, "material"}, {FgdType::Scene, "scene"}, {FgdType::Script, "script"}, {FgdType::ScriptList, "scriptlist"},
			{FgdType::ParticleSystem, "particlesystem"}, {FgdType::InstanceFile, "instance_file"}, {FgdType::InstanceVariable, "instance_variable"},
			{FgdType::InstanceParm, "instance_parm"}};
		constexpr std::string_view PortTypes[] = {"void", "integer", "bool", "string", "float", "vector", "target_destination", "color255", "ehandle", "script"};
		constexpr std::pair<std::string_view, FgdClass::Kind> Kinds[] = {{"baseclass", FgdClass::Kind::Base}, {"pointclass", FgdClass::Kind::Point}, {"solidclass", FgdClass::Kind::Solid},
			{"npcclass", FgdClass::Kind::Npc}, {"filterclass", FgdClass::Kind::Filter}, {"moveclass", FgdClass::Kind::Move}, {"keyframeclass", FgdClass::Kind::KeyFrame}};
		/// What a class without a color has
		constexpr std::array<std::uint8_t, 3> PlainColor{220, 30, 220};
		/// Includes in includes
		constexpr std::size_t Deepest = 16;
		constexpr std::size_t MostLogged = 1000;
		/// Of keys, inputs or outputs in a class, and of bytes in all. Real ones are far from both
		constexpr std::size_t MostInClass = 4096;
		constexpr std::size_t MostBytes = std::size_t(256) << 20;

		char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
		bool Same(std::string_view a, std::string_view b) { return std::ranges::equal(a, b, {}, Lower, Lower); }
		bool IsDigit(char c) { return c >= '0' && c <= '9'; }
		bool IsWord(char c) { return IsDigit(c) || c == '_' || (Lower(c) >= 'a' && Lower(c) <= 'z'); }
		bool IsBlank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0'; }

		/// Leaves this class
		struct Broken
		{
			std::string what;
		};

		std::size_t BytesOf(const FgdClass& made)
		{
			std::size_t bytes = sizeof(made) + made.description.size();
			for (const auto& helper : made.helpers)
			{
				bytes += sizeof(helper);
				for (const auto& parameter : helper.parameters)
					bytes += sizeof(parameter) + parameter.size();
			}
			for (const auto& key : made.keys)
			{
				bytes += sizeof(key) + key.name.size() + key.text.size() + key.fallback.size() + key.description.size();
				for (const auto& item : key.items)
					bytes += sizeof(item) + item.value.size() + item.text.size();
			}
			for (const auto* ports : {&made.inputs, &made.outputs})
			{
				for (const auto& port : *ports)
					bytes += sizeof(port) + port.name.size() + port.description.size();
			}
			return bytes;
		}

		/// The first one of a name counts
		void Put(std::vector<FgdPort>& ports, const FgdPort& port)
		{
			if (std::ranges::any_of(ports, [&](const FgdPort& each) { return Same(each.name, port.name); }))
				return;
			if (ports.size() >= MostInClass)
				throw Broken{"too many inputs or outputs"};
			ports.push_back(port);
		}

		void Put(std::vector<FgdKey>& keys, FgdKey key, bool own)
		{
			const auto was = std::ranges::find_if(keys, [&](const FgdKey& each) { return Same(each.name, key.name); });
			if (was == keys.end())
			{
				if (keys.size() >= MostInClass)
					throw Broken{"too many keys"};
				keys.push_back(std::move(key));
				return;
			}
			// the first one stays when they're of two types
			if (was->type != key.type)
				return;
			// flags it doesn't have itself stay too, but as in Hammer only up to the first one it has
			if (own && key.type == FgdType::Flags)
			{
				const auto count = static_cast<std::ptrdiff_t>(key.items.size());
				for (auto& item : was->items)
				{
					const auto end = key.items.begin() + count;
					if (std::ranges::find(key.items.begin(), end, item.value, &FgdItem::value) != end)
						break;
					key.items.push_back(std::move(item));
				}
			}
			*was = std::move(key);
		}
	}

	std::string_view TextOf(FgdType type)
	{
		return std::ranges::find(TypeNames, type, &std::pair<FgdType, std::string_view>::first)->second;
	}

	const FgdHelper* FgdClass::Helper(std::string_view helper) const
	{
		const auto found = std::ranges::find_if(helpers, [&](const FgdHelper& each) { return Same(each.name, helper); });
		return found != helpers.end() ? &*found : nullptr;
	}

	const FgdClass* Fgd::Find(std::string_view name) const
	{
		const auto found = byName_.find(std::string(name));
		return found != byName_.end() ? &classes_[found->second] : nullptr;
	}

	class Fgd::Reader
	{
	public:
		Reader(Fgd& fgd, std::string_view file, std::string_view text, const Include& include, std::size_t depth = 0)
			: fgd_(fgd), file_(file), text_(text), include_(include), depth_(depth)
		{
			// strings of files with Windows line ends stop there
			lines_ = text.find('\r') == text.npos;
			Next();
		}

		void Read()
		{
			while (kind_ != Kind::End && fgd_.bytes_ <= MostBytes)
			{
				if (!Is('@'))
				{
					Say("expected @");
					Skip();
					continue;
				}
				start_ = at_;
				startLine_ = line_;
				try
				{
					Section();
				}
				catch (const Broken& broken)
				{
					Say(broken.what);
					// a missing quote turns the rest inside out, so from where it started
					at_ = start_;
					line_ = startLine_;
					Skip();
				}
			}
		}

	private:
		enum class Kind
		{
			End,
			Symbol,
			Number,
			String,
			Word,
		};

		void Say(std::string_view what)
		{
			if (fgd_.log_.size() < MostLogged)
				fgd_.log_.push_back(std::format("{} {}: {}", file_, last_, what));
		}

		/// To the next line that starts with an @
		void Skip()
		{
			for (;;)
			{
				const auto end = text_.find('\n', at_);
				if (end == text_.npos)
				{
					at_ = text_.size();
					break;
				}
				at_ = end + 1;
				++line_;
				auto first = at_;
				while (first < text_.size() && IsBlank(text_[first]) && text_[first] != '\n')
					++first;
				if (first < text_.size() && text_[first] == '@')
					break;
			}
			Next();
		}

		/// Past spaces and comments. Whether there was a +
		bool SkipBlank()
		{
			bool plus = false;
			for (; at_ < text_.size(); ++at_)
			{
				const char c = text_[at_];
				if (c == '\n')
					++line_;
				else if (c == '+')
					plus = true;
				else if (c == '/')
				{
					if (at_ + 1 < text_.size() && text_[at_ + 1] == '/')
						at_ = std::min(text_.find('\n', at_), text_.size()) - 1;
				}
				else if (!IsBlank(c))
					break;
			}
			return plus;
		}

		/// Whether a string can end at that quote: what comes after one is there
		bool EndsAt(std::size_t quote) const
		{
			auto after = quote + 1;
			while (after < text_.size() && (text_[after] == ' ' || text_[after] == '\t'))
				++after;
			constexpr std::string_view follows = ":=[]+\n/";
			return after >= text_.size() || follows.contains(text_[after]);
		}

		void String()
		{
			word_.clear();
			for (;;)
			{
				// at is after its first quote
				auto end = std::min(text_.find('"', at_), text_.size());
				const auto line = std::min(text_.find('\n', at_), text_.size());
				const bool open = line < end && !(lines_ && EndsAt(end));
				if (open || end == text_.size())
				{
					end = std::min(line, end);
					Say("a quote is missing");
				}
				for (auto i = at_; i < end; ++i)
				{
					const char c = text_[i];
					line_ += c == '\n';
					// other backslashes are in paths
					if (c == '\\' && i + 1 < end && (text_[i + 1] == 'n' || text_[i + 1] == 'r'))
						word_.append(text_[++i] == 'n', '\n');
					else if (c != '\r')
						word_ += c;
				}
				at_ = open || end == text_.size() ? end : end + 1;
				if (!SkipBlank() || at_ >= text_.size() || text_[at_] != '"')
					return;
				++at_;
			}
		}

		void Next()
		{
			last_ = now_;
			SkipBlank();
			now_ = line_;
			word_.clear();
			if (at_ >= text_.size())
			{
				kind_ = Kind::End;
				return;
			}
			const char c = text_[at_];
			const auto from = at_++;
			if (c == '"')
			{
				kind_ = Kind::String;
				String();
			}
			else if (IsDigit(c) || (c == '-' && at_ < text_.size() && (IsDigit(text_[at_]) || text_[at_] == '.')))
			{
				kind_ = Kind::Number;
				while (at_ < text_.size() && (IsDigit(text_[at_]) || text_[at_] == '.'))
					++at_;
				// a name that starts with a digit
				if (at_ < text_.size() && IsWord(text_[at_]))
				{
					kind_ = Kind::Word;
					while (at_ < text_.size() && IsWord(text_[at_]))
						++at_;
				}
				word_ = text_.substr(from, at_ - from);
			}
			else if (IsWord(c))
			{
				kind_ = Kind::Word;
				while (at_ < text_.size() && IsWord(text_[at_]))
					++at_;
				word_ = text_.substr(from, at_ - from);
			}
			else
			{
				kind_ = Kind::Symbol;
				word_ = c;
			}
		}

		bool Is(char symbol) const { return kind_ == Kind::Symbol && word_[0] == symbol; }
		bool Is(std::string_view word) const { return kind_ == Kind::Word && Same(word_, word); }
		bool IsValue() const { return kind_ == Kind::String || kind_ == Kind::Number; }

		[[noreturn]] void Expected(std::string_view what) const { throw Broken{std::format("expected {}, not {}", what, kind_ == Kind::End ? "the end" : word_.substr(0, 40))}; }
		void Take(char symbol)
		{
			if (!Is(symbol))
				Expected(std::string_view(&symbol, 1));
			Next();
		}
		bool TakeIf(char symbol)
		{
			const bool is = Is(symbol);
			if (is)
				Next();
			return is;
		}
		std::string Taken()
		{
			auto word = std::exchange(word_, {});
			Next();
			return word;
		}
		std::string TakeWord(std::string_view what)
		{
			if (kind_ != Kind::Word)
				Expected(what);
			return Taken();
		}
		std::string TakeValue()
		{
			if (!IsValue())
				Expected("text");
			return Taken();
		}
		double TakeNumber()
		{
			double value = 0.0;
			if (kind_ != Kind::Number || std::from_chars(word_.data(), word_.data() + word_.size(), value).ec != std::errc())
				Expected("a number");
			Next();
			return value;
		}

		void Section()
		{
			Next();
			if (kind_ != Kind::Word)
				Expected("a class");
			const auto kind = std::ranges::find_if(Kinds, [this](const auto& each) { return Is(each.first); });
			if (kind != std::end(Kinds))
			{
				Next();
				Class(kind->second);
			}
			else if (Is("include"))
			{
				Next();
				IncludeFile(TakeValue());
			}
			else
			{
				// mapsize, materialexclusion and autovisgroup are Hammer's own
				if (!Is("mapsize") && !Is("materialexclusion") && !Is("autovisgroup"))
					Say(std::format("unknown section {}", word_.substr(0, 40)));
				Skip();
			}
		}

		void IncludeFile(const std::string& name)
		{
			if (!fgd_.read_.insert(name).second)
				return;
			const auto text = include_ && depth_ < Deepest ? include_(name) : std::nullopt;
			if (!text)
				return Say(std::format("{} isn't there", name.substr(0, 100)));
			Reader(fgd_, name, *text, include_, depth_ + 1).Read();
		}

		void Class(FgdClass::Kind kind)
		{
			FgdClass made;
			made.kind = kind;
			while (kind_ == Kind::Word)
				Specifier(made);
			Take('=');
			made.name = TakeWord("a name");
			if (TakeIf(':'))
				made.description = TakeValue();
			Take('[');
			while (kind_ == Kind::Word || kind_ == Kind::String)
				Member(made);
			Take(']');
			fgd_.bytes_ += BytesOf(made);
			if (fgd_.bytes_ > MostBytes)
				throw Broken{"too big"};
			const auto [place, fresh] = fgd_.byName_.try_emplace(made.name, fgd_.classes_.size());
			if (fresh)
				fgd_.classes_.push_back(std::move(made));
			else
				fgd_.classes_[place->second] = std::move(made);
		}

		void Specifier(FgdClass& made)
		{
			const auto name = Taken();
			if (Same(name, "halfgridsnap"))
			{
				made.halfGridSnap = true;
				return;
			}
			Take('(');
			if (Same(name, "base"))
			{
				do
					Base(made, TakeWord("a base class"));
				while (TakeIf(','));
				Take(')');
			}
			else if (Same(name, "size"))
			{
				std::array<std::array<double, 3>, 2> size;
				for (auto& each : size[0])
					each = TakeNumber();
				if (TakeIf(',') || kind_ == Kind::Number)
				{
					for (auto& each : size[1])
						each = TakeNumber();
				}
				else
				{
					for (std::size_t i = 0; i < 3; ++i)
					{
						size[1][i] = size[0][i] / 2.0;
						size[0][i] = -size[1][i];
					}
				}
				made.size = size;
				Take(')');
			}
			else if (Same(name, "color"))
			{
				auto& color = made.color.emplace();
				for (auto& each : color)
				{
					each = static_cast<std::uint8_t>(std::clamp(TakeNumber(), 0.0, 255.0));
					TakeIf(',');
				}
				Take(')');
			}
			else
			{
				FgdHelper helper{name, {}};
				while (!Is(')'))
				{
					if (kind_ == Kind::End || Is('=') || Is('['))
						Expected(")");
					if (kind_ == Kind::Symbol)
						Next();
					else if (auto parameter = Taken(); !parameter.empty())
						helper.parameters.push_back(std::move(parameter));
				}
				Next();
				made.helpers.push_back(std::move(helper));
			}
		}

		void Base(FgdClass& made, const std::string& name)
		{
			made.bases.push_back(name);
			const auto* base = fgd_.Find(name);
			if (!base)
				return Say(std::format("no base class {}", name.substr(0, 100)));
			for (const auto& key : base->keys)
				Put(made.keys, key, false);
			for (const auto& port : base->inputs)
				Put(made.inputs, port);
			for (const auto& port : base->outputs)
				Put(made.outputs, port);
			if (!made.size)
				made.size = base->size;
			// the first one's, even when it has none itself
			if (!made.color)
				made.color = base->color.value_or(PlainColor);
		}

		void Member(FgdClass& made)
		{
			for (auto* ports : {&made.inputs, &made.outputs})
			{
				if (!Is(ports == &made.inputs ? "input" : "output"))
					continue;
				Next();
				FgdPort port;
				port.name = TakeWord("a name");
				Take('(');
				const auto type = TakeWord("a type");
				const auto known = std::ranges::find_if(PortTypes, [&](std::string_view each) { return Same(each, type); });
				if (known == std::end(PortTypes))
					Say(std::format("unknown type {}", type.substr(0, 40)));
				port.type = known == std::end(PortTypes) ? "string" : *known == "ehandle" ? "target_destination" : *known;
				Take(')');
				if (TakeIf(':'))
					port.description = TakeValue();
				Put(*ports, port);
				return;
			}
			if (Is("key"))
				Next();
			FgdKey key;
			if (kind_ != Kind::Word && kind_ != Kind::String)
				Expected("a name");
			key.name = Taken();
			Take('(');
			key.report = TakeIf('*');
			const auto type = TakeWord("a type");
			const bool yesOrNo = Same(type, "boolean");
			const auto known = std::ranges::find_if(TypeNames, [&](const auto& each) { return Same(each.second, type); });
			if (known != std::end(TypeNames))
				key.type = known->first;
			else if (yesOrNo)
				key.type = FgdType::Choices;
			else
				Say(std::format("unknown type {}", type.substr(0, 40)));
			Take(')');
			for (; Is("readonly") || Is("report"); Next())
				(Is("readonly") ? key.readOnly : key.report) = true;
			key.text = key.name;
			if (TakeIf(':') && IsValue())
				key.text = Taken();
			if (TakeIf(':') && IsValue())
				key.fallback = Taken();
			if (TakeIf(':') && IsValue())
				key.description = Taken();
			// Hammer has a number in these from the start
			if (key.fallback.empty() && (key.type == FgdType::Integer || key.type == FgdType::NodeDest))
				key.fallback = "0";
			if (yesOrNo)
			{
				key.items = {{"1", "Yes"}, {"0", "No"}};
				key.fallback = Same(key.fallback, "yes") ? "1" : Same(key.fallback, "no") ? "0" : key.fallback;
			}
			if (TakeIf('='))
				Items(key);
			else if (key.type == FgdType::Flags || (key.type == FgdType::Choices && !yesOrNo))
				Say(std::format("{} has nothing to choose from", key.name.substr(0, 100)));
			const auto has = std::ranges::find_if(made.keys, [&](const FgdKey& each) { return Same(each.name, key.name); });
			if (has != made.keys.end() && has->type != key.type)
				Say(std::format("{} is there twice, as {} and as {}", key.name.substr(0, 100), TextOf(has->type), TextOf(key.type)));
			Put(made.keys, std::move(key), true);
		}

		void Items(FgdKey& key)
		{
			const bool flags = key.type == FgdType::Flags;
			std::uint32_t on = 0;
			Take('[');
			while (IsValue())
			{
				FgdItem item;
				item.value = Taken();
				if (TakeIf(':'))
					item.text = TakeValue();
				if (TakeIf(':'))
					item.on = TakeNumber() != 0.0;
				if (flags)
				{
					std::uint32_t bit = 0;
					std::from_chars(item.value.data(), item.value.data() + item.value.size(), bit);
					item.value = std::to_string(bit);
					on |= item.on ? bit : 0;
				}
				key.items.push_back(std::move(item));
			}
			Take(']');
			if (flags)
				key.fallback = std::to_string(on);
		}

		Fgd& fgd_;
		std::string file_;
		std::string_view text_;
		const Include& include_;
		std::size_t depth_;
		bool lines_ = true;
		std::size_t at_ = 0;
		std::size_t line_ = 1;
		/// The lines the word before this one and this one are on
		std::size_t last_ = 1;
		std::size_t now_ = 1;
		std::size_t start_ = 0;
		std::size_t startLine_ = 1;
		Kind kind_ = Kind::End;
		std::string word_;
	};

	void Fgd::Read(std::string_view file, std::string_view text, const Include& include)
	{
		read_ = {std::string(file)};
		Reader(*this, file, text, include).Read();
	}
}

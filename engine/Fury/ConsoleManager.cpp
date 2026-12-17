#include "ConsoleManager.h"

#include <cctype>
#include <fstream>
#include <thread>

namespace fury
{
	namespace
	{
		void (*s_FeatureBootstrap)() = nullptr;

		std::string Lower(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return value;
		}

		bool CaseInsensitiveLess(const std::string& lhs, const std::string& rhs)
		{
			std::string left = Lower(lhs);
			std::string right = Lower(rhs);
			return left == right ? lhs < rhs : left < right;
		}

		std::string JoinTokens(const std::vector<std::string>& tokens, std::size_t begin, std::size_t end)
		{
			std::string result;
			for (std::size_t i = begin; i < end; ++i)
			{
				if (!result.empty()) result += ' ';
				result += tokens[i];
			}
			return result;
		}

		int CompletionScore(const std::string& query, const std::string& candidate)
		{			if (candidate == query) return 0;
			if (candidate.compare(0, query.size(), query) == 0)
				return 100 + static_cast<int>(candidate.size() - query.size());
			const std::size_t substring = candidate.find(query);
			if (substring != std::string::npos)
				return 1000 + static_cast<int>(substring * 4 + candidate.size() - query.size());

			std::size_t cursor = 0;
			std::size_t first = std::string::npos;
			std::size_t previous = std::string::npos;
			int gaps = 0;
			for (char c : query)
			{
				const std::size_t position = candidate.find(c, cursor);
				if (position == std::string::npos) return std::numeric_limits<int>::max();
				if (first == std::string::npos) first = position;
				else gaps += static_cast<int>(position - previous - 1);
				previous = position;
				cursor = position + 1;
			}
			return 10000 + static_cast<int>(first * 4 + gaps * 8 + candidate.size() - query.size());
		}
	}

	ConsoleResult ConsoleResult::Unhandled(const std::string& message)
	{
		return { ConsoleStatus::Unhandled, message };
	}

	ConsoleResult ConsoleResult::Success(const std::string& message)
	{
		return { ConsoleStatus::Success, message };
	}

	ConsoleResult ConsoleResult::Error(const std::string& message)
	{
		return { ConsoleStatus::Error, message };
	}

	const char* ConsoleSetByName(ConsoleSetBy source)
	{
		switch (source)
		{
		case ConsoleSetBy::Constructor: return "constructor";
		case ConsoleSetBy::Base: return "base";
		case ConsoleSetBy::Default: return "default";
		case ConsoleSetBy::LuaStartup: return "lua";
		case ConsoleSetBy::Scene: return "scene";
		case ConsoleSetBy::Editor: return "editor";
		case ConsoleSetBy::Environment: return "environment";
		case ConsoleSetBy::CommandLine: return "commandline";
		case ConsoleSetBy::Code: return "code";
		case ConsoleSetBy::Console: return "console";
		}
		return "unknown";
	}

	const char* ConsoleValueTypeName(ConsoleValueType type)
	{
		switch (type)
		{
		case ConsoleValueType::Bool: return "bool";
		case ConsoleValueType::Int: return "int";
		case ConsoleValueType::Float: return "float";
		case ConsoleValueType::String: return "string";
		case ConsoleValueType::None: return "none";
		}
		return "unknown";
	}

	std::string ConsoleFlagsText(ConsoleFlags flags)
	{
		std::vector<std::string> names;
		if (HasConsoleFlag(flags, ConsoleFlags::StartupReadOnly))
		{
			names.emplace_back("read-only");
			names.emplace_back("startup-only");
		}
		else
		{
			if (HasConsoleFlag(flags, ConsoleFlags::ReadOnly)) names.emplace_back("read-only");
			if (HasConsoleFlag(flags, ConsoleFlags::StartupOnly)) names.emplace_back("startup-only");
		}
		if (HasConsoleFlag(flags, ConsoleFlags::Runtime)) names.emplace_back("runtime");
		if (names.empty()) return "none";
		std::string result;
		for (const std::string& name : names)
		{
			if (!result.empty()) result += ",";
			result += name;
		}
		return result;
	}

	ConsoleEntry::ConsoleEntry(ConsoleDescriptor descriptor)
		: m_Descriptor(std::move(descriptor)), m_LastSetBy(static_cast<int>(m_Descriptor.last_set_by))
	{
	}

	ConsoleDescriptor ConsoleEntry::SnapshotDescriptor() const
	{
		ConsoleDescriptor descriptor = m_Descriptor;
		descriptor.last_set_by = LastSetBy();
		return descriptor;
	}

	void ConsoleEntry::Deactivate()
	{
		std::lock_guard<std::mutex> lock(m_ExecutionMutex);
		m_Active.store(false);
	}

	bool ConsoleEntry::GetValue(std::string&, std::string& error) const
	{
		error = Descriptor().name + " is a command";
		return false;
	}

	bool ConsoleEntry::ValidateValue(const std::string&, std::string&, std::string& error) const
	{
		error = Descriptor().name + " is a command";
		return false;
	}

	bool ConsoleEntry::SetValue(const std::string&, ConsoleSetBy, std::string& error)
	{
		error = Descriptor().name + " is a command";
		return false;
	}

	bool ConsoleEntry::ResetToDefault(std::string& error)
	{
		error = Descriptor().name + " is a command";
		return false;
	}

	ConsoleResult ConsoleEntry::Execute(const std::vector<std::string>&)
	{
		return ConsoleResult::Error(Descriptor().name + " is a variable");
	}

	ConsoleManager& ConsoleManager::Instance()
	{
		static ConsoleManager* manager = new ConsoleManager();
		static std::atomic<int> state{0};
		static thread_local bool initializing = false;
		if (state.load(std::memory_order_acquire) != 2 && !initializing)
		{
			int expected = 0;
			if (state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
			{
				initializing = true;
				if (s_FeatureBootstrap) s_FeatureBootstrap();
				state.store(2, std::memory_order_release);
				initializing = false;
			}
			else
			{
				while (state.load(std::memory_order_acquire) != 2) std::this_thread::yield();
			}
		}
		return *manager;
	}

	void ConsoleManager::SetFeatureBootstrap(void (*bootstrap)())
	{
		s_FeatureBootstrap = bootstrap;
	}

	ConsoleManager::ConsoleManager()
	{
		ConsoleDescriptor help;
		help.name = "help";
		help.kind = ConsoleKind::Command;
		help.group = "console";
		help.help = "Show console variable or command help";
		help.argument_pattern = "<name>";
		Register(std::make_shared<ConsoleCommandEntry>(std::move(help),
			[this](const std::vector<std::string>& args) { return Help(args); }));

		ConsoleDescriptor list;
		list.name = "console.list";
		list.kind = ConsoleKind::Command;
		list.group = "console";
		list.help = "List console variables and commands";
		list.argument_pattern = "[filter] [group]";
		Register(std::make_shared<ConsoleCommandEntry>(std::move(list),
			[this](const std::vector<std::string>& args) { return List(args); }));
	}

	bool ConsoleManager::Register(const std::shared_ptr<ConsoleEntry>& entry)
	{
		if (!entry)
		{
			std::cerr << "Console registration rejected: null entry" << std::endl;
			return false;
		}
		ConsoleDescriptor descriptor = entry->SnapshotDescriptor();
		descriptor.name = CanonicalName(descriptor.name);
		if (descriptor.name.empty() || descriptor.group.empty() || descriptor.help.empty() ||
			descriptor.help.find('\n') != std::string::npos)
		{
			std::cerr << "Console registration rejected for '" << descriptor.name <<
				"': name, group, and one-line help are required" << std::endl;
			return false;
		}
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (m_Entries.find(descriptor.name) != m_Entries.end())
		{
			std::cerr << "Console registration rejected: duplicate name '" << descriptor.name << "'" << std::endl;
			return false;
		}
		m_Entries.emplace(descriptor.name, entry);
		entry->SetStartupWindowOpen(m_StartupWindowOpen.load());
		return true;
	}

	void ConsoleManager::Unregister(const std::string& name, const ConsoleEntry* entry)
	{
		std::shared_ptr<ConsoleEntry> removed;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			auto found = m_Entries.find(CanonicalName(name));
			if (found != m_Entries.end() && found->second.get() == entry)
			{
				removed = found->second;
				m_Entries.erase(found);
			}
		}
		if (removed) removed->Deactivate();
	}

	std::shared_ptr<ConsoleEntry> ConsoleManager::Find(const std::string& name) const
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		auto found = m_Entries.find(CanonicalName(name));
		return found == m_Entries.end() ? nullptr : found->second;
	}

	std::vector<ConsoleDescriptor> ConsoleManager::Enumerate() const
	{
		std::vector<ConsoleDescriptor> snapshot;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			snapshot.reserve(m_Entries.size());
			for (const auto& pair : m_Entries)
				snapshot.push_back(pair.second->SnapshotDescriptor());
		}
		std::sort(snapshot.begin(), snapshot.end(), [](const ConsoleDescriptor& left, const ConsoleDescriptor& right)
		{
			if (left.group != right.group) return CaseInsensitiveLess(left.group, right.group);
			return CaseInsensitiveLess(left.name, right.name);
		});
		return snapshot;
	}

	std::vector<ConsoleDescriptor> ConsoleManager::Complete(const std::string& query, std::size_t maxResults) const
	{
		std::vector<ConsoleDescriptor> results;
		if (query.empty() || maxResults == 0) return results;
		const std::string canonicalQuery = CanonicalName(query);
		std::vector<std::pair<int, ConsoleDescriptor>> matches;
		for (const ConsoleDescriptor& descriptor : Enumerate())
		{
			const int score = CompletionScore(canonicalQuery, descriptor.name);
			if (score != std::numeric_limits<int>::max()) matches.emplace_back(score, descriptor);
		}
		std::sort(matches.begin(), matches.end(), [](const auto& left, const auto& right)
		{
			if (left.first != right.first) return left.first < right.first;
			return CaseInsensitiveLess(left.second.name, right.second.name);
		});
		const std::size_t count = std::min(maxResults, matches.size());
		results.reserve(count);
		for (std::size_t i = 0; i < count; ++i) results.push_back(std::move(matches[i].second));
		return results;
	}

	ConsoleManager::Snapshot ConsoleManager::EnumerateEntries() const
	{
		Snapshot snapshot;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			snapshot.reserve(m_Entries.size());
			for (const auto& pair : m_Entries)
				snapshot.push_back(pair.second);
		}
		std::sort(snapshot.begin(), snapshot.end(), [](const auto& lhs, const auto& rhs)
		{
			const ConsoleDescriptor& left = lhs->Descriptor();
			const ConsoleDescriptor& right = rhs->Descriptor();
			if (left.group != right.group) return CaseInsensitiveLess(left.group, right.group);
			return CaseInsensitiveLess(left.name, right.name);
		});
		return snapshot;
	}

	bool ConsoleManager::Tokenize(const std::string& line, std::vector<std::string>& tokens, std::string& error)
	{
		tokens.clear();
		error.clear();
		std::string token;
		char quote = 0;
		bool escaped = false;
		bool started = false;
		for (char c : line)
		{
			if (escaped)
			{
				token += c;
				escaped = false;
				started = true;
				continue;
			}
			if (c == '\\' && quote != 0)
			{
				escaped = true;
				continue;
			}
			if (quote != 0)
			{
				if (c == quote) quote = 0;
				else token += c;
				started = true;
				continue;
			}
			if (c == '\'' || c == '"')
			{
				quote = c;
				started = true;
			}
			else if (std::isspace(static_cast<unsigned char>(c)))
			{
				if (started)
				{
					tokens.push_back(token);
					token.clear();
					started = false;
				}
			}
			else
			{
				token += c;
				started = true;
			}
		}
		if (escaped || quote != 0)
		{
			error = "unterminated quoted string or escape";
			return false;
		}
		if (started) tokens.push_back(token);
		return true;
	}

	ConsoleResult ConsoleManager::Execute(const std::string& line, ConsoleSetBy source)
	{
		std::vector<std::string> tokens;
		std::string error;
		if (!Tokenize(line, tokens, error)) return ConsoleResult::Error(error);
		if (tokens.empty()) return ConsoleResult::Success();

		for (std::size_t count = tokens.size(); count > 0; --count)
		{
			auto command = Find(JoinTokens(tokens, 0, count));
			if (!command || command->Descriptor().kind != ConsoleKind::Command) continue;
			if (count + 1 == tokens.size() && tokens[count] == "?")
				return Help({ command->Descriptor().name });
			std::vector<std::string> args(tokens.begin() + count, tokens.end());
			return command->Execute(args);
		}

		auto entry = Find(tokens[0]);
		if (!entry) return ConsoleResult::Unhandled("Unknown console command '" + tokens[0] + "'");
		if (tokens.size() == 2 && tokens[1] == "?")
			return Help({ tokens[0] });
		if (tokens.size() > 2)
			return ConsoleResult::Error(entry->Descriptor().name + " expects one value; quote string values containing spaces");
		if (tokens.size() == 1)
		{
			std::string value;
			if (!entry->GetValue(value, error)) return ConsoleResult::Error(error);
			return ConsoleResult::Success(entry->Descriptor().name + " = " + value +
				" (set by " + ConsoleSetByName(entry->LastSetBy()) + ")");
		}
		return Set(entry->Descriptor().name, tokens[1], source);
	}

	ConsoleResult ConsoleManager::Set(const std::string& name, const std::string& value, ConsoleSetBy source)
	{
		auto entry = Find(name);
		if (!entry) return ConsoleResult::Unhandled("Unknown console variable '" + name + "'");
		if (entry->Descriptor().kind != ConsoleKind::Variable)
			return ConsoleResult::Error(name + " is a command");
		std::string error;
		if (!entry->SetValue(value, source, error)) return ConsoleResult::Error(error);
		std::string current;
		if (!entry->GetValue(current, error)) return ConsoleResult::Error(error);
		return ConsoleResult::Success(entry->Descriptor().name + " = " + current +
			" (set by " + ConsoleSetByName(entry->LastSetBy()) + ")");
	}

	ConsoleResult ConsoleManager::SetWithCurrentPriority(const std::string& name, const std::string& value)
	{
		auto entry = Find(name);
		if (!entry) return ConsoleResult::Unhandled("Unknown console variable '" + name + "'");
		return Set(name, value, entry->LastSetBy());
	}

	void ConsoleManager::ResetToDefaults()
	{
		for (const auto& entry : EnumerateEntries())
		{
			if (entry->Descriptor().kind != ConsoleKind::Variable) continue;
			if (HasConsoleFlag(entry->Descriptor().flags, ConsoleFlags::StartupReadOnly)) continue;
			std::string error;
			entry->ResetToDefault(error);
		}
	}

	void ConsoleManager::CloseStartupWindow()
	{
		m_StartupWindowOpen.store(false);
		for (const auto& entry : EnumerateEntries()) entry->SetStartupWindowOpen(false);
	}

	std::string ConsoleManager::CanonicalName(const std::string& name)
	{
		return Lower(name);
	}

	std::string ConsoleManager::FormatValue(const std::shared_ptr<ConsoleEntry>& entry) const
	{
		std::string value;
		std::string error;
		if (!entry->GetValue(value, error)) return "<unavailable: " + error + ">";
		return value;
	}

	std::string ConsoleManager::FormatHelp(const ConsoleDescriptor& descriptor, const std::string& current) const
	{
		std::ostringstream output;
		output << descriptor.name;
		if (!descriptor.argument_pattern.empty()) output << " " << descriptor.argument_pattern;
		output << "\n  kind: " << (descriptor.kind == ConsoleKind::Variable ? "variable" : "command") <<
			"\n  group: " << descriptor.group;
		if (descriptor.kind == ConsoleKind::Variable)
			output << "\n  type: " << ConsoleValueTypeName(descriptor.value_type) <<
				"\n  default: " << descriptor.default_text << "\n  current: " << current;
		output << "\n  flags: " << ConsoleFlagsText(descriptor.flags) <<
			"\n  set by: " << ConsoleSetByName(descriptor.last_set_by) <<
			"\n  " << descriptor.help;
		return output.str();
	}

	ConsoleResult ConsoleManager::Help(const std::vector<std::string>& args)
	{
		if (args.empty()) return ConsoleResult::Error("usage: help <name>");
		const std::string name = JoinTokens(args, 0, args.size());
		auto entry = Find(name);
		if (!entry) return ConsoleResult::Error("Unknown console command '" + name + "'");
		return ConsoleResult::Success(FormatHelp(entry->SnapshotDescriptor(), FormatValue(entry)));
	}

	ConsoleResult ConsoleManager::List(const std::vector<std::string>& args)
	{
		if (args.size() > 2) return ConsoleResult::Error("usage: console.list [filter] [group]");
		std::string filter = args.empty() ? "" : Lower(args[0]);
		std::string group = args.size() < 2 ? "" : Lower(args[1]);
		std::ostringstream output;
		std::string current_group;
		for (const auto& entry : EnumerateEntries())
		{
			if (!entry->IsActive()) continue;
			ConsoleDescriptor descriptor = entry->SnapshotDescriptor();
			if (!filter.empty() && Lower(descriptor.name).find(filter) == std::string::npos) continue;
			if (!group.empty() && Lower(descriptor.group) != group) continue;
			if (descriptor.group != current_group)
			{
				if (!current_group.empty()) output << "\n";
				current_group = descriptor.group;
				output << "[" << current_group << "]\n";
			}
			output << descriptor.name;
			if (descriptor.kind == ConsoleKind::Variable)
				output << " (variable:" << ConsoleValueTypeName(descriptor.value_type) << ") = " << FormatValue(entry);
			else
				output << " " << descriptor.argument_pattern << " (command)";
			output << " - " << descriptor.help << "\n";
		}
		if (output.str().empty()) return ConsoleResult::Success("No matching console entries");
		return ConsoleResult::Success(output.str());
	}

	ConsoleRegistration::ConsoleRegistration(ConsoleRegistration&& other) noexcept
		: m_Manager(other.m_Manager), m_Name(std::move(other.m_Name)), m_Entry(other.m_Entry)
	{
		other.m_Manager = nullptr;
		other.m_Entry = nullptr;
	}

	ConsoleRegistration& ConsoleRegistration::operator = (ConsoleRegistration&& other) noexcept
	{
		if (this == &other) return *this;
		Reset();
		m_Manager = other.m_Manager;
		m_Name = std::move(other.m_Name);
		m_Entry = other.m_Entry;
		other.m_Manager = nullptr;
		other.m_Entry = nullptr;
		return *this;
	}

	ConsoleRegistration::~ConsoleRegistration()
	{
		Reset();
	}

	void ConsoleRegistration::Register(ConsoleManager* manager, const std::shared_ptr<ConsoleEntry>& entry)
	{
		Reset();
		if (!manager) manager = &ConsoleManager::Instance();
		if (!manager->Register(entry)) return;
		m_Manager = manager;
		m_Name = entry->Descriptor().name;
		m_Entry = entry.get();
	}

	void ConsoleRegistration::Reset()
	{
		if (m_Manager) m_Manager->Unregister(m_Name, m_Entry);
		m_Manager = nullptr;
		m_Entry = nullptr;
		m_Name.clear();
	}

	ConsoleCommandEntry::ConsoleCommandEntry(ConsoleDescriptor descriptor, Callback callback)
		: ConsoleEntry(std::move(descriptor)), m_Callback(std::move(callback))
	{
	}

	ConsoleResult ConsoleCommandEntry::Execute(const std::vector<std::string>& args)
	{
		auto lock = LockExecution();
		if (!IsActive()) return ConsoleResult::Error(Descriptor().name + " is no longer registered");
		return m_Callback ? m_Callback(args) : ConsoleResult::Error(Descriptor().name + " has no handler");
	}

	ConsoleCommand::ConsoleCommand(const std::string& name, const std::string& argument_pattern,
		const std::string& help, const std::string& group, ConsoleCommandEntry::Callback callback,
		ConsoleFlags flags, ConsoleManager* manager)
	{
		ConsoleDescriptor descriptor;
		descriptor.name = ConsoleManager::CanonicalName(name);
		descriptor.kind = ConsoleKind::Command;
		descriptor.group = group;
		descriptor.help = help;
		descriptor.argument_pattern = argument_pattern;
		descriptor.flags = flags;
		Register(manager, std::make_shared<ConsoleCommandEntry>(std::move(descriptor), std::move(callback)));
	}
}

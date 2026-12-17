#ifndef _FURY_CONSOLE_MANAGER_H_
#define _FURY_CONSOLE_MANAGER_H_

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Macros.h"

namespace fury
{
	enum class ConsoleStatus
	{
		Unhandled,
		Success,
		Error
	};

	struct FURY_API ConsoleResult
	{
		ConsoleStatus status = ConsoleStatus::Unhandled;
		std::string text;

		static ConsoleResult Unhandled(const std::string& message = "");
		static ConsoleResult Success(const std::string& message = "");
		static ConsoleResult Error(const std::string& message);
	};

	enum class ConsoleSetBy : int
	{
		Constructor = 0,
		Base = 1,
		Default = 2,
		LuaStartup = 3,
		Scene = 4,
		Editor = 5,
		Environment = 6,
		CommandLine = 7,
		Code = 8,
		Console = 9
	};

	// True for the sources a startup-read-only variable accepts while the
	// startup window is open: every config layer and the process sources.
	inline bool IsConsoleStartupSource(ConsoleSetBy source)
	{
		return source != ConsoleSetBy::Code && source != ConsoleSetBy::Console;
	}

	enum class ConsoleFlags : unsigned int
	{
		None = 0,
		ReadOnly = 1u << 0,
		StartupOnly = 1u << 1,
		Runtime = 1u << 2,
		StartupReadOnly = 1u << 3
	};

	inline ConsoleFlags operator | (ConsoleFlags lhs, ConsoleFlags rhs)
	{
		return static_cast<ConsoleFlags>(static_cast<unsigned int>(lhs) | static_cast<unsigned int>(rhs));
	}

	inline bool HasConsoleFlag(ConsoleFlags value, ConsoleFlags flag)
	{
		return (static_cast<unsigned int>(value) & static_cast<unsigned int>(flag)) != 0;
	}

	enum class ConsoleKind
	{
		Variable,
		Command
	};

	enum class ConsoleValueType
	{
		None,
		Bool,
		Int,
		Float,
		String
	};

	struct FURY_API ConsoleDescriptor
	{
		std::string name;
		ConsoleKind kind = ConsoleKind::Variable;
		ConsoleValueType value_type = ConsoleValueType::None;
		std::string group;
		std::string help;
		std::string default_text;
		std::string argument_pattern;
		ConsoleFlags flags = ConsoleFlags::Runtime;
		ConsoleSetBy last_set_by = ConsoleSetBy::Constructor;
	};

	FURY_API const char* ConsoleSetByName(ConsoleSetBy source);
	FURY_API const char* ConsoleValueTypeName(ConsoleValueType type);
	FURY_API std::string ConsoleFlagsText(ConsoleFlags flags);

	class FURY_API ConsoleEntry
	{
	public:
		ConsoleEntry(ConsoleDescriptor descriptor);
		virtual ~ConsoleEntry() = default;

		const ConsoleDescriptor& Descriptor() const { return m_Descriptor; }
		ConsoleDescriptor SnapshotDescriptor() const;
		ConsoleSetBy LastSetBy() const { return static_cast<ConsoleSetBy>(m_LastSetBy.load()); }
		void MarkSetBy(ConsoleSetBy source) { m_LastSetBy.store(static_cast<int>(source)); }
		bool IsActive() const { return m_Active.load(); }
		void Deactivate();
		void SetStartupWindowOpen(bool open) { m_StartupWindowOpen.store(open); }

		virtual bool GetValue(std::string& value, std::string& error) const;
		virtual bool ValidateValue(const std::string& text, std::string& canonical, std::string& error) const;
		virtual bool SetValue(const std::string& text, ConsoleSetBy source, std::string& error);
		// Writes the hardcoded default back regardless of priority and flags.
		virtual bool ResetToDefault(std::string& error);
		virtual ConsoleResult Execute(const std::vector<std::string>& args);

	protected:
		std::unique_lock<std::mutex> LockExecution() const { return std::unique_lock<std::mutex>(m_ExecutionMutex); }
		bool StartupWindowOpen() const { return m_StartupWindowOpen.load(); }

	private:
		ConsoleDescriptor m_Descriptor;
		std::atomic<int> m_LastSetBy;
		std::atomic<bool> m_Active{ true };
		std::atomic<bool> m_StartupWindowOpen{ true };
		mutable std::mutex m_ExecutionMutex;
	};

	class FURY_API ConsoleManager
	{
	public:
		using Snapshot = std::vector<std::shared_ptr<ConsoleEntry>>;

		ConsoleManager();
		~ConsoleManager() = default;

		static ConsoleManager& Instance();
		static void SetFeatureBootstrap(void (*bootstrap)());

		bool Register(const std::shared_ptr<ConsoleEntry>& entry);
		void Unregister(const std::string& name, const ConsoleEntry* entry);
		std::shared_ptr<ConsoleEntry> Find(const std::string& name) const;
		std::vector<ConsoleDescriptor> Enumerate() const;
		std::vector<ConsoleDescriptor> Complete(const std::string& query, std::size_t maxResults = 8) const;

		ConsoleResult Execute(const std::string& line, ConsoleSetBy source = ConsoleSetBy::Console);
		ConsoleResult Set(const std::string& name, const std::string& value,
			ConsoleSetBy source = ConsoleSetBy::Code);
		ConsoleResult SetWithCurrentPriority(const std::string& name, const std::string& value);
		// Resets every runtime-capable variable to its hardcoded default.
		// Startup-read-only variables keep their live value.
		void ResetToDefaults();
		void CloseStartupWindow();
		bool StartupWindowOpen() const { return m_StartupWindowOpen.load(); }

		static std::string CanonicalName(const std::string& name);
		static bool Tokenize(const std::string& line, std::vector<std::string>& tokens, std::string& error);

	private:
		Snapshot EnumerateEntries() const;
		ConsoleResult List(const std::vector<std::string>& args);
		ConsoleResult Help(const std::vector<std::string>& args);
		std::string FormatValue(const std::shared_ptr<ConsoleEntry>& entry) const;
		std::string FormatHelp(const ConsoleDescriptor& descriptor, const std::string& current) const;

		mutable std::mutex m_Mutex;
		std::unordered_map<std::string, std::shared_ptr<ConsoleEntry>> m_Entries;
		std::atomic<bool> m_StartupWindowOpen{ true };
	};

	template<typename T>
	struct ConsoleTypeTraits;

	template<>
	struct ConsoleTypeTraits<bool>
	{
		static ConsoleValueType Type() { return ConsoleValueType::Bool; }
		static std::string ToString(bool value) { return value ? "1" : "0"; }
		static bool FromString(const std::string& text, bool& value)
		{
			std::string lower = ConsoleManager::CanonicalName(text);
			if (lower == "1" || lower == "true") value = true;
			else if (lower == "0" || lower == "false") value = false;
			else return false;
			return true;
		}
	};

	template<>
	struct ConsoleTypeTraits<int>
	{
		static ConsoleValueType Type() { return ConsoleValueType::Int; }
		static std::string ToString(int value) { return std::to_string(value); }
		static bool FromString(const std::string& text, int& value)
		{
			if (text.empty()) return false;
			const char* first = text.data();
			const char* last = first + text.size();
			auto result = std::from_chars(first, last, value);
			return result.ec == std::errc() && result.ptr == last;
		}
	};

	template<>
	struct ConsoleTypeTraits<float>
	{
		static ConsoleValueType Type() { return ConsoleValueType::Float; }
		static std::string ToString(float value)
		{
			std::ostringstream stream;
			stream.imbue(std::locale::classic());
			stream << std::setprecision(std::numeric_limits<float>::max_digits10) << value;
			return stream.str();
		}
		static bool FromString(const std::string& text, float& value)
		{
			if (text.empty()) return false;
			char* end = nullptr;
			errno = 0;
			value = std::strtof(text.c_str(), &end);
			return errno == 0 && end == text.c_str() + text.size() && std::isfinite(value);
		}
	};

	template<>
	struct ConsoleTypeTraits<std::string>
	{
		static ConsoleValueType Type() { return ConsoleValueType::String; }
		static const std::string& ToString(const std::string& value) { return value; }
		static bool FromString(const std::string& text, std::string& value)
		{
			value = text;
			return true;
		}
	};

	class FURY_API ConsoleRegistration
	{
	public:
		ConsoleRegistration() = default;
		ConsoleRegistration(const ConsoleRegistration&) = delete;
		ConsoleRegistration& operator = (const ConsoleRegistration&) = delete;
		ConsoleRegistration(ConsoleRegistration&& other) noexcept;
		ConsoleRegistration& operator = (ConsoleRegistration&& other) noexcept;
		~ConsoleRegistration();

		bool IsRegistered() const { return m_Manager != nullptr; }

	protected:
		void Register(ConsoleManager* manager, const std::shared_ptr<ConsoleEntry>& entry);
		void Reset();

		ConsoleManager* m_Manager = nullptr;
		std::string m_Name;
		const ConsoleEntry* m_Entry = nullptr;
	};

	template<typename T>
	class ConsoleTypedEntry : public ConsoleEntry
	{
	public:
		using Getter = std::function<bool(T&, std::string&)>;
		using Setter = std::function<bool(const T&, std::string&)>;
		using Validator = std::function<bool(const T&, std::string&)>;

		ConsoleTypedEntry(ConsoleDescriptor descriptor, Getter getter, Setter setter, Validator validator = {})
			: ConsoleEntry(std::move(descriptor)), m_Getter(std::move(getter)), m_Setter(std::move(setter)), m_Validator(std::move(validator))
		{
		}

		bool GetValue(std::string& value, std::string& error) const override
		{
			auto lock = LockExecution();
			if (!IsActive())
			{
				error = Descriptor().name + " is no longer registered";
				return false;
			}
			T current{};
			if (!m_Getter(current, error))
			{
				if (error.empty()) error = Descriptor().name + " is unavailable";
				return false;
			}
			value = ConsoleTypeTraits<T>::ToString(current);
			return true;
		}

		bool ValidateValue(const std::string& text, std::string& canonical, std::string& error) const override
		{
			auto lock = LockExecution();
			T parsed{};
			if (!ConsoleTypeTraits<T>::FromString(text, parsed))
			{
				error = Descriptor().name + " expects " + ConsoleValueTypeName(Descriptor().value_type) + "; got '" + text + "'";
				return false;
			}
			if (m_Validator && !m_Validator(parsed, error))
			{
				if (error.empty()) error = Descriptor().name + " value is out of range";
				return false;
			}
			canonical = ConsoleTypeTraits<T>::ToString(parsed);
			return true;
		}

		bool SetValue(const std::string& text, ConsoleSetBy source, std::string& error) override
		{
			auto lock = LockExecution();
			if (!IsActive())
			{
				error = Descriptor().name + " is no longer registered";
				return false;
			}
			if (HasConsoleFlag(Descriptor().flags, ConsoleFlags::StartupReadOnly))
			{
				if (!StartupWindowOpen() || !IsConsoleStartupSource(source))
				{
					error = Descriptor().name + " is startup-read-only";
					return false;
				}
			}
			else
			{
				if (HasConsoleFlag(Descriptor().flags, ConsoleFlags::ReadOnly))
				{
					error = Descriptor().name + " is read-only";
					return false;
				}
				if (HasConsoleFlag(Descriptor().flags, ConsoleFlags::StartupOnly) &&
					(source == ConsoleSetBy::Code || source == ConsoleSetBy::Console))
				{
					error = Descriptor().name + " is startup-only";
					return false;
				}
			}
			if (static_cast<int>(source) < static_cast<int>(LastSetBy()))
			{
				error = Descriptor().name + " was set by " + ConsoleSetByName(LastSetBy()) +
					"; rejected lower-priority " + ConsoleSetByName(source) + " write";
				return false;
			}
			T parsed{};
			if (!ConsoleTypeTraits<T>::FromString(text, parsed))
			{
				error = Descriptor().name + " expects " + ConsoleValueTypeName(Descriptor().value_type) + "; got '" + text + "'";
				return false;
			}
			if (m_Validator && !m_Validator(parsed, error))
			{
				if (error.empty()) error = Descriptor().name + " value is out of range";
				return false;
			}
			if (!m_Setter(parsed, error))
			{
				if (error.empty()) error = Descriptor().name + " is unavailable";
				return false;
			}
			MarkSetBy(source);
			return true;
		}

		bool ResetToDefault(std::string& error) override
		{
			auto lock = LockExecution();
			if (!IsActive())
			{
				error = Descriptor().name + " is no longer registered";
				return false;
			}
			T parsed{};
			if (!ConsoleTypeTraits<T>::FromString(Descriptor().default_text, parsed))
			{
				error = Descriptor().name + " has no usable default";
				return false;
			}
			if (!m_Setter(parsed, error))
			{
				if (error.empty()) error = Descriptor().name + " is unavailable";
				return false;
			}
			MarkSetBy(ConsoleSetBy::Constructor);
			return true;
		}

	private:
		Getter m_Getter;
		Setter m_Setter;
		Validator m_Validator;
	};

	template<typename T>
	class ConsoleVariable : public ConsoleRegistration
	{
	public:
		using Validator = typename ConsoleTypedEntry<T>::Validator;

		ConsoleVariable(const std::string& name, const T& initial, const std::string& help,
			const std::string& group = "general", ConsoleFlags flags = ConsoleFlags::Runtime,
			ConsoleManager* manager = nullptr, Validator validator = {})
		{
			auto storage = std::make_shared<T>(initial);
			ConsoleDescriptor descriptor;
			descriptor.name = ConsoleManager::CanonicalName(name);
			descriptor.kind = ConsoleKind::Variable;
			descriptor.value_type = ConsoleTypeTraits<T>::Type();
			descriptor.group = group;
			descriptor.help = help;
			descriptor.default_text = ConsoleTypeTraits<T>::ToString(initial);
			descriptor.flags = flags;
			auto entry = std::make_shared<ConsoleTypedEntry<T>>(std::move(descriptor),
				[storage](T& value, std::string&) { value = *storage; return true; },
				[storage](const T& value, std::string&) { *storage = value; return true; }, std::move(validator));
			Register(manager, entry);
		}
	};

	template<typename T>
	class ConsoleStartupReadOnlyVariable : public ConsoleVariable<T>
	{
	public:
		using Validator = typename ConsoleVariable<T>::Validator;

		ConsoleStartupReadOnlyVariable(const std::string& name, const T& initial, const std::string& help,
			const std::string& group = "general", ConsoleManager* manager = nullptr, Validator validator = {})
			: ConsoleVariable<T>(name, initial, help, group, ConsoleFlags::StartupReadOnly, manager, std::move(validator))
		{
		}
	};

	template<typename T>
	class ConsoleVariableRef : public ConsoleRegistration
	{
	public:
		using Validator = typename ConsoleTypedEntry<T>::Validator;

		ConsoleVariableRef(const std::string& name, T& storage, const std::string& help,
			const std::string& group = "general", ConsoleFlags flags = ConsoleFlags::Runtime,
			ConsoleManager* manager = nullptr, Validator validator = {})
		{
			ConsoleDescriptor descriptor;
			descriptor.name = ConsoleManager::CanonicalName(name);
			descriptor.kind = ConsoleKind::Variable;
			descriptor.value_type = ConsoleTypeTraits<T>::Type();
			descriptor.group = group;
			descriptor.help = help;
			descriptor.default_text = ConsoleTypeTraits<T>::ToString(storage);
			descriptor.flags = flags;
			auto entry = std::make_shared<ConsoleTypedEntry<T>>(std::move(descriptor),
				[&storage](T& value, std::string&) { value = storage; return true; },
				[&storage](const T& value, std::string&) { storage = value; return true; }, std::move(validator));
			Register(manager, entry);
		}
	};

	template<typename T>
	class ConsoleVariableAccessor : public ConsoleRegistration
	{
	public:
		using Getter = typename ConsoleTypedEntry<T>::Getter;
		using Setter = typename ConsoleTypedEntry<T>::Setter;
		using Validator = typename ConsoleTypedEntry<T>::Validator;

		ConsoleVariableAccessor(const std::string& name, Getter getter, Setter setter,
			const T& default_value, const std::string& help, const std::string& group = "general",
			ConsoleFlags flags = ConsoleFlags::Runtime, ConsoleManager* manager = nullptr, Validator validator = {})
		{
			ConsoleDescriptor descriptor;
			descriptor.name = ConsoleManager::CanonicalName(name);
			descriptor.kind = ConsoleKind::Variable;
			descriptor.value_type = ConsoleTypeTraits<T>::Type();
			descriptor.group = group;
			descriptor.help = help;
			descriptor.default_text = ConsoleTypeTraits<T>::ToString(default_value);
			descriptor.flags = flags;
			auto entry = std::make_shared<ConsoleTypedEntry<T>>(std::move(descriptor),
				std::move(getter), std::move(setter), std::move(validator));
			Register(manager, entry);
		}
	};

	template<typename T>
	class ConsoleStartupReadOnlyVariableAccessor : public ConsoleVariableAccessor<T>
	{
	public:
		using Getter = typename ConsoleVariableAccessor<T>::Getter;
		using Setter = typename ConsoleVariableAccessor<T>::Setter;
		using Validator = typename ConsoleVariableAccessor<T>::Validator;

		ConsoleStartupReadOnlyVariableAccessor(const std::string& name, Getter getter, Setter setter,
			const T& default_value, const std::string& help, const std::string& group = "general",
			ConsoleManager* manager = nullptr, Validator validator = {})
			: ConsoleVariableAccessor<T>(name, std::move(getter), std::move(setter), default_value, help, group,
				ConsoleFlags::StartupReadOnly, manager, std::move(validator))
		{
		}
	};

	class FURY_API ConsoleCommandEntry : public ConsoleEntry
	{
	public:
		using Callback = std::function<ConsoleResult(const std::vector<std::string>&)>;
		ConsoleCommandEntry(ConsoleDescriptor descriptor, Callback callback);
		ConsoleResult Execute(const std::vector<std::string>& args) override;

	private:
		Callback m_Callback;
	};

	class FURY_API ConsoleCommand : public ConsoleRegistration
	{
	public:
		ConsoleCommand(const std::string& name, const std::string& argument_pattern,
			const std::string& help, const std::string& group, ConsoleCommandEntry::Callback callback,
			ConsoleFlags flags = ConsoleFlags::Runtime, ConsoleManager* manager = nullptr);
	};
}

#endif // _FURY_CONSOLE_MANAGER_H_

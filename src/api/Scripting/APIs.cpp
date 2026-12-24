

#include "../Impl.hpp"
#include "../API.hpp"
#include "APIs.hpp"
#include "../../runtime.hpp"
#include "../../helpers/v8.hpp"
#include "../../helpers/v8conversion.hpp"
#include <Server/Components/Pawn/pawn.hpp>
#include <chrono>

// funcName -> AMX public index. Avoids re-scanning the AMX public table on
// every CallPublic for names JS calls repeatedly. -1 caches a lookup miss.
static FlatHashMap<Impl::String, int> s_publicIdxCache;

void ClearScriptingPublicCache()
{
	s_publicIdxCache.clear();
}

nlohmann::json V8ToValue(v8::Isolate* isolate,
                         v8::Local<v8::Context> ctx,
                         v8::Local<v8::Value> v)
{
	if (v->IsInt32())
		return v->Int32Value(ctx).FromJust();

	if (v->IsNumber())
		return v->NumberValue(ctx).FromJust();

	if (v->IsBoolean())
		return v->BooleanValue(isolate);

	if (v->IsString())
		return *v8::String::Utf8Value(isolate, v);

	return nullptr;
}

namespace
{

// Per-section timing for CallPublic, gated by g_profilingEnabled so the
// steady_clock::now() calls (and their overhead) are skipped entirely when
// profiling is off - this must not add cost to the normal hot path.
struct ProfileSection
{
	long long totalNs = 0;
	long long calls = 0;

	void Add(long long ns)
	{
		totalNs += ns;
		calls++;
	}
};

struct CallPublicProfile
{
	ProfileSection lookup;  // V8 funcName extract + public-index cache/FindPublic
	ProfileSection push;    // format parse + arg conversion/push loop
	ProfileSection exec;    // amx_Exec itself
	ProfileSection release; // Release(savedHEA) + V8 return value marshalling
};

CallPublicProfile& GetProfile()
{
	static CallPublicProfile profile;
	return profile;
}

// Single-threaded (main thread only touches this, same as the rest of the
// V8/AMX bridge), so a plain bool is enough - no atomics needed.
bool g_profilingEnabled = false;

nlohmann::json ProfileSectionToJson(const ProfileSection& s)
{
	nlohmann::json j;
	j["calls"] = s.calls;
	j["totalUs"] = s.totalNs / 1000.0;
	j["avgUs"] = s.calls > 0 ? (double)s.totalNs / (double)s.calls / 1000.0 : 0.0;
	return j;
}

// JS -> Pawn: calls a Pawn public by name with any number of extra args.
// Supports: int, float, bool, string - auto-converted from JS types.
// Usage: __internal_omp.Scripting.CallPublic("OnPlayerConnect", playerid)
struct OMP_NODE_API_Scripting_CallPublic
{
	OMP_NODE_API_Scripting_CallPublic()
	{
		APIManager::Instance().Register("Scripting", "CallPublic", &Call_internal);
	}

	static void Call_internal(const v8::FunctionCallbackInfo<v8::Value>& info)
	{
		using Clock = std::chrono::steady_clock;
		auto elapsedNs = [](Clock::time_point a, Clock::time_point b)
		{
			return std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count();
		};

		const bool profiling = g_profilingEnabled;
		Clock::time_point t0, t1, t2, t3;
		if (profiling)
			t0 = Clock::now();

		v8::Isolate* isolate = info.GetIsolate();
		v8::Local<v8::Context> ctx = isolate->GetEnteredOrMicrotaskContext();

		V8_CHECK(info.Length() >= 1, "at least 1 argument expected");
		V8_TO_STRING(info[0], funcName);

		auto pawn = Runtime::Instance().GetPawnComponent();
		auto script = pawn->mainScript();

		int idx;
		auto cached = s_publicIdxCache.find(funcName);
		if (cached != s_publicIdxCache.end())
		{
			idx = cached->second;
		}
		else if (script->FindPublic(funcName.c_str(), &idx) == AMX_ERR_NONE)
		{
			s_publicIdxCache.emplace(funcName, idx);
		}
		else
		{
			s_publicIdxCache.emplace(funcName, -1);
			idx = -1;
		}

		if (profiling)
		{
			t1 = Clock::now();
			GetProfile().lookup.Add(elapsedNs(t0, t1));
		}

		if (idx < 0)
		{
			info.GetReturnValue().Set(v8::Integer::New(isolate, 0));
			return;
		}

		cell savedHEA = script->GetHEA();

		// Optional format string as second arg: "ifsb" -> int, float, string, bool.
		// callPublic("Func", "if", intVal, floatVal)
		// callPublic("Func", intVal, floatVal)  <- old style, type-inferred
		bool hasFormat = info.Length() >= 2 && info[1]->IsString();
		std::string fmt;
		int argsStart = 1;
		if (hasFormat)
		{
			V8_TO_STRING(info[1], fmtStr);
			fmt = fmtStr;
			argsStart = 2;
		}

		// Push args in reverse order (AMX stack convention).
		for (int i = info.Length() - 1; i >= argsStart; i--)
		{
			v8::Local<v8::Value> v = info[i];

			if (hasFormat)
			{
				int fmtIdx = i - argsStart;
				if (fmtIdx < 0 || fmtIdx >= (int)fmt.size())
					continue;

				switch (fmt[fmtIdx])
				{
				case 'f':
				{
					float f = (float)v->NumberValue(ctx).FromJust();
					script->Push(amx_ftoc(f));
					break;
				}
				case 'i':
				case 'd':
					script->Push((cell)v->Int32Value(ctx).FromJust());
					break;
				case 's':
				{
					Impl::String str;
					helpers::SafeToString(v, isolate, ctx, str);
					script->PushString(nullptr, nullptr, str, false, false);
					break;
				}
				case 'b':
					script->Push((cell)(v->BooleanValue(isolate) ? 1 : 0));
					break;
				}
			}
			else
			{
				if (v->IsString())
				{
					Impl::String str;
					helpers::SafeToString(v, isolate, ctx, str);
					script->PushString(nullptr, nullptr, str, false, false);
				}
				else if (v->IsBoolean())
				{
					script->Push((cell)(v->BooleanValue(isolate) ? 1 : 0));
				}
				else if (v->IsInt32())
				{
					script->Push((cell)v->Int32Value(ctx).FromJust());
				}
				else if (v->IsNumber())
				{
					float f = (float)v->NumberValue(ctx).FromJust();
					script->Push(amx_ftoc(f));
				}
			}
		}

		if (profiling)
		{
			t2 = Clock::now();
			GetProfile().push.Add(elapsedNs(t1, t2));
		}

		cell ret = DefaultReturnValue_False;
		script->Exec(&ret, idx);

		if (profiling)
		{
			t3 = Clock::now();
			GetProfile().exec.Add(elapsedNs(t2, t3));
		}

		script->Release(savedHEA);

		info.GetReturnValue().Set(v8::Integer::New(isolate, (int32_t)ret));

		if (profiling)
		{
			GetProfile().release.Add(elapsedNs(t3, Clock::now()));
		}
	}
} OMP_NODE_API_Scripting_CallPublic_instance;

// Toggles per-section CallPublic profiling. Off by default - adds ~4
// steady_clock::now() calls per CallPublic when on, so leave disabled except
// during a deliberate benchmark run.
struct OMP_NODE_API_Scripting_SetCallPublicProfiling
{
	OMP_NODE_API_Scripting_SetCallPublicProfiling()
	{
		APIManager::Instance().Register("Scripting", "SetCallPublicProfiling", &Call_internal);
	}

	static void Call_internal(const v8::FunctionCallbackInfo<v8::Value>& info)
	{
		v8::Isolate* isolate = info.GetIsolate();
		V8_CHECK(info.Length() >= 1, "1 argument expected");
		g_profilingEnabled = info[0]->BooleanValue(isolate);
		info.GetReturnValue().Set(v8::Boolean::New(isolate, g_profilingEnabled));
	}
} OMP_NODE_API_Scripting_SetCallPublicProfiling_instance;

// Returns accumulated CallPublic section timings as JSON:
// { lookup, push, exec, release } each { calls, totalUs, avgUs }.
struct OMP_NODE_API_Scripting_GetCallPublicProfile
{
	OMP_NODE_API_Scripting_GetCallPublicProfile()
	{
		APIManager::Instance().Register("Scripting", "GetCallPublicProfile", &Call_internal);
	}

	static void Call_internal(const v8::FunctionCallbackInfo<v8::Value>& info)
	{
		v8::Isolate* isolate = info.GetIsolate();
		auto& profile = GetProfile();

		nlohmann::json report;
		report["lookup"] = ProfileSectionToJson(profile.lookup);
		report["push"] = ProfileSectionToJson(profile.push);
		report["exec"] = ProfileSectionToJson(profile.exec);
		report["release"] = ProfileSectionToJson(profile.release);

		info.GetReturnValue().Set(helpers::JsonToV8(isolate, report));
	}
} OMP_NODE_API_Scripting_GetCallPublicProfile_instance;

// Zeroes accumulated CallPublic section timings.
struct OMP_NODE_API_Scripting_ResetCallPublicProfile
{
	OMP_NODE_API_Scripting_ResetCallPublicProfile()
	{
		APIManager::Instance().Register("Scripting", "ResetCallPublicProfile", &Call_internal);
	}

	static void Call_internal(const v8::FunctionCallbackInfo<v8::Value>& info)
	{
		GetProfile() = CallPublicProfile{};
		info.GetReturnValue().Set(v8::Boolean::New(info.GetIsolate(), true));
	}
} OMP_NODE_API_Scripting_ResetCallPublicProfile_instance;

} // namespace

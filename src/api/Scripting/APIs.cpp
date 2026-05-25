

#include "../Impl.hpp"
#include "../API.hpp"
#include "../../runtime.hpp"
#include "../../helpers/v8.hpp"
#include "../../helpers/v8conversion.hpp"
#include <Server/Components/Pawn/pawn.hpp>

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
		v8::Isolate* isolate = info.GetIsolate();
		v8::Local<v8::Context> ctx = isolate->GetEnteredOrMicrotaskContext();

		V8_CHECK(info.Length() >= 1, "at least 1 argument expected");
		V8_TO_STRING(info[0], funcName);

		auto pawn = Runtime::Instance().GetPawnComponent();
		auto script = pawn->mainScript();

		int idx;
		if (script->FindPublic(funcName.c_str(), &idx) != AMX_ERR_NONE)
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

		cell ret = DefaultReturnValue_False;
		script->Exec(&ret, idx);
		script->Release(savedHEA);

		info.GetReturnValue().Set(v8::Integer::New(isolate, (int32_t)ret));
	}
} OMP_NODE_API_Scripting_CallPublic_instance;

} // namespace

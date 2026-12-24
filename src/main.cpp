#include <sdk.hpp>

#include "omp-node.hpp"
#include "runtime.hpp"
#include "./api/Impl.hpp"
#include "./api/Pools.hpp"
#include "./api/Scripting/APIs.hpp"
#include <Server/Components/Pawn/Impl/pawn_impl.hpp>

static cell AMX_NATIVE_CALL native_Node_FireEvent(AMX* amx, const cell* params)
{
    // Pawn signature: native Node_FireEvent(const name[], const data[] = "");
    int numArgs = params[0] / sizeof(cell);
    if (numArgs < 1)
        return 0;

    char* name = nullptr;
    amx_StrParam(amx, params[1], name);
    if (!name)
        return 0;

    char emptyStr[] = "";
    char* data = emptyStr;
    if (numArgs >= 2)
        amx_StrParam(amx, params[2], data);
    if (!data)
        data = emptyStr;

    // Fires the event to all running JS resources
    OMPNODE_CallEvent(StringView(name), OmpNodeEventBadRet::None, Impl::String(data));
    return 1;
}

static cell AMX_NATIVE_CALL native_Node_DispatchEvent(AMX* amx, const cell* params)
{
    // Pawn signature: native Node_DispatchEvent(const name[], const format[] = "", ...);
    // format specifiers: 'i'/'d' = int, 'f' = float, 's' = string, 'b' = bool
    int numArgs = params[0] / sizeof(cell);
    if (numArgs < 1)
        return 0;

    char* name = nullptr;
    amx_StrParam(amx, params[1], name);
    if (!name)
        return 0;

    Impl::DynamicArray<OmpNodeEventArg> args;

    if (numArgs >= 2)
    {
        char* format = nullptr;
        amx_StrParam(amx, params[2], format);

        if (format)
        {
            int fmtLen = (int)strlen(format);
            for (int i = 0; i < fmtLen; i++)
            {
                int paramIdx = 3 + i;
                if (paramIdx > numArgs)
                    break;

                cell* addr = nullptr;
                amx_GetAddr(amx, params[paramIdx], &addr);
                if (!addr)
                    continue;

                switch (format[i])
                {
                case 'i':
                case 'd':
                    args.push_back({ int32_t(*addr), OmpNodeEventArgType::Int32 });
                    break;
                case 'f':
                    args.push_back({ amx_ctof(*addr), OmpNodeEventArgType::Float });
                    break;
                case 'b':
                    args.push_back({ bool(*addr != 0), OmpNodeEventArgType::Bool });
                    break;
                case 's':
                {
                    char* str = nullptr;
                    amx_StrParam(amx, params[paramIdx], str);
                    args.push_back({ Impl::String(str ? str : ""), OmpNodeEventArgType::String });
                    break;
                }
                default:
                    break;
                }
            }
        }
    }

    if (strcmp(name, "playerSpawn") == 0 && args.size() == 1 && args[0].type == OmpNodeEventArgType::Int32)
    {
        int playerId = std::get<int>(args[0].value);
        IPlayer* player = Runtime::Instance().GetCore()->getPlayers().get(playerId);
        if (player)
        {
            Runtime::Instance().DispatchEvents("playerSpawn", true, OmpNodeEventBadRet::None, uintptr_t(player));
        }
        return 1;
    }

    if (strcmp(name, "playerDeath") == 0 && args.size() == 3
        && args[0].type == OmpNodeEventArgType::Int32
        && args[1].type == OmpNodeEventArgType::Int32
        && args[2].type == OmpNodeEventArgType::Int32)
    {
        int playerId = std::get<int>(args[0].value);
        int killerId = std::get<int>(args[1].value);
        int reason   = std::get<int>(args[2].value);
        IPlayer* player = Runtime::Instance().GetCore()->getPlayers().get(playerId);
        IPlayer* killer = Runtime::Instance().GetCore()->getPlayers().get(killerId);
        if (player)
        {
            Runtime::Instance().DispatchEvents("playerDeath", true, OmpNodeEventBadRet::None, uintptr_t(player), uintptr_t(killer), reason);
        }
        return 1;
    }

    OmpNodeEventArgList list = { args.size(), args.data() };
    Runtime::Instance().DispatchEvents(Impl::String(name), false, OmpNodeEventBadRet::None, list);
    return 1;
}

class OmpNodeComponent final : public IOmpNodeComponent, public CoreEventHandler, public PawnEventHandler
{
	StringView componentName() const override
	{
		return "OmpNode";
	}

	SemanticVersion componentVersion() const override
	{
		return SemanticVersion(0, 0, 0, 0);
	}

	void onLoad(ICore* c) override
	{
		core = c;

		omp_initialize_capi(&ompapi);

		runtime = &Runtime::Instance();
		runtime->Init(c, &ompapi);

		core->getEventDispatcher().addEventHandler(this);


		c->printLn("OmpNode component loaded");
	}

	void onAmxLoad(IPawnScript& script) override
    {
        script.Register("Node_FireEvent", native_Node_FireEvent);
        script.Register("Node_DispatchEvent", native_Node_DispatchEvent);
        ClearScriptingPublicCache();
    }

    void onAmxUnload(IPawnScript& script) override
    {
        ClearScriptingPublicCache();
    }

	void onInit(IComponentList* components) override
	{
		pawnComponent_ = components->queryComponent<IPawnComponent>();
		if (pawnComponent_)
		{
			setAmxFunctions(pawnComponent_->getAmxFunctions());
			pawnComponent_->getEventDispatcher().addEventHandler(this);
			Runtime::Instance().SetPawnComponent(pawnComponent_);
		}

		NodeOmpPool::Instance().Init(core, components);
		NodeOmpPool::Instance().AddPoolEvents();
	}

	void provideConfiguration(ILogger& logger, IEarlyConfig& config, bool defaults) override
	{
		if (defaults)
		{
			config.setStrings("node.resources", Span<const StringView>());
			config.setStrings("node.cli_args", Span<const StringView>());

			// inspector
			config.setBool("node.inspector.enable", false);
			config.setInt("node.inspector.port", 9229);
			config.setString("node.inspector.host", "127.0.0.1");
			config.setBool("node.inspector.wait", false);

			// hitch logging
			config.setBool("node.hitch_log.enable", false);
			config.setBool("node.hitch_log.tick_enable", true);
			config.setInt("node.hitch_log.tick_warn_ms", 5);
			config.setInt("node.hitch_log.promise_warn_ms", 100);
			config.setInt("node.hitch_log.listener_warn_ms", 50);
			config.setInt("node.hitch_log.repeat_ms", 100);
		}
		else
		{
			if (config.getType("node.resources") == ConfigOptionType_None)
			{
				config.setStrings("node.resources", Span<const StringView>());
			}

			if (config.getType("node.cli_args") == ConfigOptionType_None)
			{
				config.setStrings("node.cli_args", Span<const StringView>());
			}

			if (config.getType("node.inspector.enable") == ConfigOptionType_None)
			{
				config.setBool("node.inspector.enable", false);
			}

			if (config.getType("node.inspector.port") == ConfigOptionType_None)
			{
				config.setInt("node.inspector.port", 9229);
			}

			if (config.getType("node.inspector.host") == ConfigOptionType_None)
			{
				config.setString("node.inspector.host", "127.0.0.1");
			}

			if (config.getType("node.inspector.wait") == ConfigOptionType_None)
			{
				config.setBool("node.inspector.wait", false);
			}

			if (config.getType("node.hitch_log.enable") == ConfigOptionType_None)
			{
				config.setBool("node.hitch_log.enable", false);
			}

			if (config.getType("node.hitch_log.tick_enable") == ConfigOptionType_None)
			{
				config.setBool("node.hitch_log.tick_enable", true);
			}

			if (config.getType("node.hitch_log.tick_warn_ms") == ConfigOptionType_None)
			{
				config.setInt("node.hitch_log.tick_warn_ms", 5);
			}

			if (config.getType("node.hitch_log.promise_warn_ms") == ConfigOptionType_None)
			{
				config.setInt("node.hitch_log.promise_warn_ms", 100);
			}

			if (config.getType("node.hitch_log.listener_warn_ms") == ConfigOptionType_None)
			{
				config.setInt("node.hitch_log.listener_warn_ms", 50);
			}

			if (config.getType("node.hitch_log.repeat_ms") == ConfigOptionType_None)
			{
				config.setInt("node.hitch_log.repeat_ms", 100);
			}
		}
	}

	void onFree(IComponent* component) override
	{
	}

	void onReady() override
	{
		runtime->RunResources();
	}

	void onTick(Microseconds elapsed, TimePoint now) override
	{
		runtime->BeginServerTick();

		const auto runtimeTickStart = std::chrono::steady_clock::now();
		runtime->Tick();
		runtime->RecordHitchSample("__node_runtime_tick", runtimeTickStart);

		auto resources = *runtime->GetResources();
		for (auto resource : resources)
		{
			const auto resourceTickStart = std::chrono::steady_clock::now();
			resource->Tick();
			runtime->RecordHitchSample("__resource_tick:" + resource->GetName(), resourceTickStart);
		}
	}

	void reset() override
	{
		free();
	}

	void free() override
	{
		delete this;
	}

	void createJSApi_UNSAFEINTERNAL(IOmpNodeAPI* api) override
	{
		APIManager::Instance().Register(api->GetGroup().to_string(), api->GetName().to_string(), reinterpret_cast<APIHandlerFunc_t>(api->GetJSAPIHandlerFunction()), true);
	}

	void processV8ArgumentsIntoOmpNodeArgs_UNSAFEINTERNAL(void* V8Info, const OmpNodeAPIArgList& retArgList, OmpNodeAPIProcessor handler) override
	{
		const v8::FunctionCallbackInfo<v8::Value>& info = *reinterpret_cast<v8::FunctionCallbackInfo<v8::Value>*>(V8Info);

		v8::Isolate* isolate = info.GetIsolate();
		v8::Local<v8::Context> ctx = isolate->GetEnteredOrMicrotaskContext();

		if (!(info.Length() == retArgList.size))
		{
			helpers::Throw(isolate, (std::to_string(2) + " arguments expected"));
			return;
		};

		for (int i = 0; i < retArgList.size; i++)
		{
			auto arg = retArgList.data[i];
			if (arg.type == OmpNodeAPIArgType::Int32)
			{
				auto value = std::get<int32_t*>(arg.value);
				V8_TO_INT32(info[i], temp);
				*value = temp;
			}
			else if (arg.type == OmpNodeAPIArgType::UInt32)
			{
				auto value = std::get<uint32_t*>(arg.value);
				V8_TO_UINT32(info[i], temp);
				*value = temp;
			}
			else if (arg.type == OmpNodeAPIArgType::UInt8)
			{
				auto value = std::get<uint8_t*>(arg.value);
				V8_TO_UINT8(info[i], temp);
				*value = temp;
			}
			else if (arg.type == OmpNodeAPIArgType::Ptr)
			{
				auto value = std::get<VoidPtr>(arg.value);
				V8_TO_UINTPTR(info[i], temp);
				value = VoidPtr(temp);
			}
			else if (arg.type == OmpNodeAPIArgType::String)
			{
				auto value = std::get<JSString*>(arg.value);
				V8_TO_STRING(info[i], temp);
				*value = temp;
			}
			else if (arg.type == OmpNodeAPIArgType::Bool)
			{
				auto value = std::get<bool*>(arg.value);
				V8_TO_BOOLEAN(info[i], temp);
				*value = temp;
			}
			else if (arg.type == OmpNodeAPIArgType::Float)
			{
				auto value = std::get<float*>(arg.value);
				V8_TO_FLOAT(info[i], temp);
				*value = temp;
			}
			else
			{
				helpers::Throw(isolate, ("Failed to convert value, this type conversion is not handled"));
				return;
			}
		}

		auto result = handler();
		info.GetReturnValue().Set(helpers::JsonToV8(isolate, result));
	}

	bool callEvent_UNSAFEINTERNAL(StringView eventName, bool waitForPromise, OmpNodeEventBadRet badRet, const OmpNodeEventArgList& argList) override
	{
		return Runtime::Instance().DispatchEvents(eventName.to_string(), waitForPromise, badRet, argList);
	}

	~OmpNodeComponent()
	{
		NodeOmpPool::Instance().RemovePoolEvents();
		if (core != nullptr)
		{
			runtime->Dispose();
		}

		if (pawnComponent_)
		{
			pawnComponent_->getEventDispatcher().removeEventHandler(this);
		}
	}

	ICore* core = nullptr;
	IPawnComponent* pawnComponent_ = nullptr;
	Runtime* runtime = nullptr;
	OMPAPI_t ompapi;
};

COMPONENT_ENTRY_POINT()
{
	return new OmpNodeComponent();
}

#include "common.hpp"
#include "runtime.hpp"
#include "api/Impl.hpp"
#include "json.hpp"
#include "helpers/v8.hpp"
#include <ghc/filesystem.hpp>
#include <algorithm>
#include <fstream>

namespace
{
void RuntimeGCPrologue(v8::Isolate* isolate, v8::GCType type, v8::GCCallbackFlags flags, void* data)
{
	static_cast<Runtime*>(data)->OnGCPrologue(type, flags);
}

void RuntimeGCEpilogue(v8::Isolate* isolate, v8::GCType type, v8::GCCallbackFlags flags, void* data)
{
	static_cast<Runtime*>(data)->OnGCEpilogue(type, flags);
}

Impl::String GCTypeName(v8::GCType type)
{
	Impl::String name;

	if (type & v8::kGCTypeScavenge)
		name += "scavenge+";
	if (type & v8::kGCTypeMinorMarkCompact)
		name += "minor_mark_compact+";
	if (type & v8::kGCTypeMarkSweepCompact)
		name += "mark_sweep_compact+";
	if (type & v8::kGCTypeIncrementalMarking)
		name += "incremental_marking+";
	if (type & v8::kGCTypeProcessWeakCallbacks)
		name += "weak_callbacks+";

	if (name.empty())
		return "unknown";

	name.pop_back();
	return name;
}

bool IsWrapperHitchSample(const Impl::String& name)
{
	return name.rfind("__node_runtime_tick", 0) == 0 ||
		name.rfind("__resource_tick:", 0) == 0;
}
}

bool Runtime::Init(ICore* c, OMPAPI_t* oapi)
{
	core = c;
	ompapi = oapi;

	auto result = node::InitializeOncePerProcess(GetNodeArgs(), { node::ProcessInitializationFlags::kNoInitializeV8, node::ProcessInitializationFlags::kNoInitializeNodeV8Platform });

	if (result->early_return())
	{
		for (auto& error : result->errors())
		{
			core->logLn(LogLevel::Error, "Error while initializing node: %s", error.c_str());
		}

		return false;
	}

	platform = node::MultiIsolatePlatform::Create(4);
	if (!platform)
	{
		return false;
	}

	v8::V8::InitializePlatform(platform.get());
	v8::V8::Initialize();

	isolate = node::NewIsolate(node::CreateArrayBufferAllocator(), uv_default_loop(), platform.get());
	if (!isolate)
	{
		return false;
	}

	isolate->AddGCPrologueCallback(RuntimeGCPrologue, this);
	isolate->AddGCEpilogueCallback(RuntimeGCEpilogue, this);

	// node::IsolateSettings is;
	// node::SetIsolateUpForNode(isolate, is);

	// IsWorker data slot
	// isolate->SetData(v8::Isolate::GetNumberOfDataSlots() - 1, new bool(false));

	{
		v8::Locker locker(isolate);
		v8::Isolate::Scope isolateScope(isolate);
		v8::HandleScope handleScope(isolate);

		/*
			Load here only needs for debugging as this environment only used as a parent for real environments
		*/

		// node::LoadEnvironment(parentEnv, "console.log('PARENT INIT'); setInterval(() => {}, 1000);");
	}

	StoreExtraNodeConfig();
	EventManager::Instance().Initialize(ompapi);

	return true;
}

void Runtime::RunResources()
{
	auto resourcePaths = GetResourcePathsFromconfig();

	for (auto resourcePath : resourcePaths)
	{
		std::ifstream ifs;
		auto path = ghc::filesystem::canonical("./");
		path /= resourcePath.data();
		path /= "omp-node.json";

		core->logLn(LogLevel::Message, "Loading omp-node resource: %s", path.string().c_str());

		ifs.open(path.string(), std::ifstream::in);

		nlohmann::json resourceConfig;
		try
		{
			resourceConfig = nlohmann::json::parse(ifs, nullptr, true /* allow_exceptions */, true /* ignore_comments */);
		}
		catch (nlohmann::json::exception const& e)
		{
			core->logLn(LogLevel::Error, "Error while parsing resource %s config file: %s", resourcePath.data(), e.what());
		}
		catch (std::ios_base::failure const& e)
		{
			core->logLn(LogLevel::Error, "Error while parsing resource %s config file: %s", resourcePath.data(), e.what());
		}

		if (!(resourceConfig.is_null() || resourceConfig.is_discarded() || !resourceConfig.is_object()))
		{
			ResourceInfo resourceInfo;

			if (resourceConfig["name"].is_null() || resourceConfig["entry"].is_null())
			{
				core->logLn(LogLevel::Error, "Error while parsing resource %s config file: Unable to retrieve basic resource config values", resourcePath.data());
				continue;
			}

			resourceInfo.path = Impl::String(resourcePath.data(), resourcePath.size());
			resourceInfo.name = resourceConfig["name"];
			resourceInfo.entryFile = resourceConfig["entry"];
			resourceInfo.configVersion = (!resourceConfig["configVersion"].is_null()) ? ConfigVersion(resourceConfig["configVersion"].get<int>()) : ConfigVersion::Unknown;

			auto resource = CreateImpl(resourceInfo);
			resource->Start();
		}
	}
}

Resource* Runtime::CreateImpl(const ResourceInfo& resource)
{
	auto res = new Resource { this, resource };
	resources.insert(res);
	return res;
}

void Runtime::Tick()
{
	v8::Locker locker(isolate);
	v8::Isolate::Scope isolateScope(isolate);
	v8::SealHandleScope seal(isolate);

	// uv_run(uv_default_loop(), UV_RUN_NOWAIT);
	const auto drainStart = std::chrono::steady_clock::now();
	platform->FlushForegroundTasks(isolate);
	RecordHitchSample("__node_parent_platform_tasks", drainStart, false);
}

void Runtime::BeginServerTick()
{
	FlushHitchSummary();
	hitchTickStats.clear();
	hitchTickTotalUs = 0;
	hitchTickCalls = 0;
}

void Runtime::RecordHitchSample(const Impl::String& name, long long durationUs, bool includeInTotal)
{
	if (!hitchLogConfig.enabled || durationUs <= 0)
	{
		return;
	}

	if (includeInTotal)
	{
		hitchTickTotalUs += durationUs;
		hitchTickCalls++;
	}

	for (auto& stat : hitchTickStats)
	{
		if (stat.name == name)
		{
			stat.totalUs += durationUs;
			if (includeInTotal)
			{
				stat.calls++;
			}
			if (durationUs > stat.maxUs)
			{
				stat.maxUs = durationUs;
			}
			return;
		}
	}

	HitchTickStat stat;
	stat.name = name;
	stat.totalUs = durationUs;
	stat.maxUs = durationUs;
	stat.calls = includeInTotal ? 1 : 0;
	hitchTickStats.push_back(stat);
}

void Runtime::OnGCPrologue(v8::GCType type, v8::GCCallbackFlags flags)
{
	gcStart = std::chrono::steady_clock::now();
	gcType = type;
}

void Runtime::OnGCEpilogue(v8::GCType type, v8::GCCallbackFlags flags)
{
	if (gcStart.time_since_epoch().count() == 0)
	{
		return;
	}

	RecordHitchSample("__v8_gc:" + GCTypeName(gcType), gcStart, false);
	gcStart = {};
}

void Runtime::FlushHitchSummary()
{
	if (!hitchLogConfig.enabled ||
		!hitchLogConfig.tickEnabled ||
		!core ||
		hitchTickTotalUs < static_cast<long long>(hitchLogConfig.tickWarnMs) * 1000 ||
		hitchTickStats.empty())
	{
		return;
	}

	const auto now = std::chrono::steady_clock::now();
	if (lastHitchSummaryLog.time_since_epoch().count() != 0)
	{
		const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastHitchSummaryLog).count();
		if (elapsedMs < hitchLogConfig.repeatMs)
		{
			return;
		}
	}
	lastHitchSummaryLog = now;

	auto stats = hitchTickStats;
	std::sort(
		stats.begin(),
		stats.end(),
		[](const HitchTickStat& lhs, const HitchTickStat& rhs)
		{
			return lhs.totalUs > rhs.totalUs;
		});

	Impl::String details;
	const int detailCount = std::min<int>(5, stats.size());
	const HitchTickStat* topCause = &stats[0];
	for (const auto& stat : stats)
	{
		if (!IsWrapperHitchSample(stat.name))
		{
			topCause = &stat;
			break;
		}
	}

	for (int i = 0; i < detailCount; i++)
	{
		if (!details.empty())
		{
			details += ", ";
		}

		details += stats[i].name;
		details += "[calls=" + std::to_string(stats[i].calls);
		details += " total_ms=" + std::to_string(stats[i].totalUs / 1000.0);
		details += " max_ms=" + std::to_string(stats[i].maxUs / 1000.0);
		details += "]";
	}

	core->logLn(
		LogLevel::Warning,
		"[omp-node][tick-hitch] total_ms=%.3f calls=%d top=%s top_ms=%.3f top_calls=%d top_max_ms=%.3f cause=%s cause_ms=%.3f cause_calls=%d cause_max_ms=%.3f details=%s",
		hitchTickTotalUs / 1000.0,
		hitchTickCalls,
		stats[0].name.c_str(),
		stats[0].totalUs / 1000.0,
		stats[0].calls,
		stats[0].maxUs / 1000.0,
		topCause->name.c_str(),
		topCause->totalUs / 1000.0,
		topCause->calls,
		topCause->maxUs / 1000.0,
		details.c_str());
}

void Runtime::Dispose()
{
	auto resources = *GetResources();
	for (auto resource : resources)
	{
		resource->Stop();
	}

	isolate->RemoveGCPrologueCallback(RuntimeGCPrologue, this);
	isolate->RemoveGCEpilogueCallback(RuntimeGCEpilogue, this);

	bool platform_finished = false;
	platform->AddIsolateFinishedCallback(
		isolate,
		[](void* data)
		{
			*static_cast<bool*>(data) = true;
		},
		&platform_finished);
	platform->UnregisterIsolate(isolate);

	{
		v8::SealHandleScope seal(isolate);

		auto uv_loop = uv_default_loop();
		{
			v8::Locker locker(isolate);
			v8::Isolate::Scope isolate_scope(isolate);
			while (!platform_finished)
			{
				uv_run(uv_loop, UV_RUN_ONCE);
				platform->DrainTasks(isolate);
			}

			uv_loop_close(uv_loop);
		}
	}

	isolate->Dispose();
	isolate = nullptr;

	v8::V8::Dispose();
	v8::V8::DisposePlatform();
	node::FreePlatform(platform.release());

	node::TearDownOncePerProcess();
}

std::vector<Impl::String> Runtime::GetNodeArgs()
{
	// https://nodejs.org/docs/latest-v18.x/api/cli.html#options
	std::vector<Impl::String> args = { "omp-server", "--experimental-default-type=module" };

	if (core)
	{
		std::vector<StringView> argsFromConfig(core->getConfig().getStringsCount("node.cli_args"));
		core->getConfig().getStrings("node.cli_args", Span<StringView>(argsFromConfig.data(), argsFromConfig.size()));

		for (auto arg : argsFromConfig)
		{
			args.push_back(arg.to_string());
		}
	}

	return args;
}

void Runtime::StoreExtraNodeConfig()
{
	inspectorConfig.enabled = *core->getConfig().getBool("node.inspector.enable");
	inspectorConfig.host = core->getConfig().getString("node.inspector.host").to_string();
	inspectorConfig.port = *core->getConfig().getInt("node.inspector.port");
	inspectorConfig.wait = *core->getConfig().getBool("node.inspector.wait");

	hitchLogConfig.enabled = *core->getConfig().getBool("node.hitch_log.enable");
	hitchLogConfig.tickEnabled = *core->getConfig().getBool("node.hitch_log.tick_enable");
	hitchLogConfig.tickWarnMs = *core->getConfig().getInt("node.hitch_log.tick_warn_ms");
	hitchLogConfig.promiseWarnMs = *core->getConfig().getInt("node.hitch_log.promise_warn_ms");
	hitchLogConfig.listenerWarnMs = *core->getConfig().getInt("node.hitch_log.listener_warn_ms");
	hitchLogConfig.repeatMs = *core->getConfig().getInt("node.hitch_log.repeat_ms");

	if (core)
	{
		core->logLn(
			LogLevel::Message,
			"[omp-node] Hitch logging %s (tick_enable=%s, tick_warn_ms=%d, promise_warn_ms=%d, listener_warn_ms=%d, repeat_ms=%d)",
			hitchLogConfig.enabled ? "ENABLED" : "disabled",
			hitchLogConfig.tickEnabled ? "true" : "false",
			hitchLogConfig.tickWarnMs,
			hitchLogConfig.promiseWarnMs,
			hitchLogConfig.listenerWarnMs,
			hitchLogConfig.repeatMs);
	}
}

std::vector<StringView> Runtime::GetResourcePathsFromconfig()
{
	std::vector<StringView> resourcePaths;
	if (core)
	{
		resourcePaths = std::vector<StringView>(core->getConfig().getStringsCount("node.resources"));
		core->getConfig().getStrings("node.resources", Span<StringView>(resourcePaths.data(), resourcePaths.size()));
	}

	return resourcePaths;
}

#pragma once
#include "resource.hpp"

#include <chrono>

struct IPawnComponent;

class Runtime
{
	struct InspectorConfig
	{
		bool enabled;
		Impl::String host;
		int port;
		bool wait;
	};

	struct HitchLogConfig
	{
		bool enabled;
		bool tickEnabled;
		int tickWarnMs;
		int promiseWarnMs;
		int listenerWarnMs;
		int repeatMs;
	};

	struct HitchTickStat
	{
		Impl::String name;
		long long totalUs = 0;
		long long maxUs = 0;
		int calls = 0;
	};

public:
	Runtime() = default;

	bool Init(ICore* c, OMPAPI_t* oapi);

	void Tick();

	void Dispose();

	void RunResources();

	Resource* CreateImpl(const ResourceInfo& resource);

	template <typename... Args>
	bool DispatchEvents(const Impl::String& name, bool waitForPromise, OmpNodeEventBadRet badRet, Args... args)
	{
		const auto dispatchStart = std::chrono::steady_clock::now();
		auto resources = *GetResources();
		bool result = true;
		for (auto resource : resources)
		{
			result = resource->DispatchEvent(name, waitForPromise, badRet, args...);
			switch (badRet)
			{
			case OmpNodeEventBadRet::False:
				if (!result)
				{
					RecordHitchSample(name, dispatchStart);
					return false;
				}
				break;
			case OmpNodeEventBadRet::True:
				if (result)
				{
					RecordHitchSample(name, dispatchStart);
					return true;
				}
				break;
			case OmpNodeEventBadRet::None:
			default:
				break;
			}
		}

		RecordHitchSample(name, dispatchStart);
		return result;
	}

	bool DispatchEvents(const Impl::String& name, bool waitForPromise, OmpNodeEventBadRet badRet, const OmpNodeEventArgList& argList)
	{
		const auto dispatchStart = std::chrono::steady_clock::now();
		auto resources = *GetResources();
		bool result = true;
		for (auto resource : resources)
		{
			result = resource->DispatchEvent(name, waitForPromise, badRet, argList);
			switch (badRet)
			{
			case OmpNodeEventBadRet::False:
				if (!result)
				{
					RecordHitchSample(name, dispatchStart);
					return false;
				}
				break;
			case OmpNodeEventBadRet::True:
				if (result)
				{
					RecordHitchSample(name, dispatchStart);
					return true;
				}
				break;
			case OmpNodeEventBadRet::None:
			default:
				break;
			}
		}

		RecordHitchSample(name, dispatchStart);
		return result;
	}

	node::Environment* GetParentEnv() const
	{
		return parentEnv;
	}

	v8::Local<v8::Context> GetContext()
	{
		return context.Get(isolate);
	}

	void DestroyImpl(Resource* impl)
	{
		resources.erase(impl);
		delete impl;
	}

	node::MultiIsolatePlatform* GetPlatform() const
	{
		return platform.get();
	}

	v8::Isolate* GetIsolate() const
	{
		return isolate;
	}

	FlatHashSet<Resource*>* GetResources()
	{
		return &resources;
	}

	Resource* GetResource(const Impl::String& name)
	{
		for (auto resource : resources)
		{
			if (resource->GetName() == name)
			{
				return resource;
			}
		}
		return nullptr;
	}

	ICore* GetCore()
	{
		return core;
	}

	IPawnComponent* GetPawnComponent()
	{
		return pawnComponent_;
	}

	void SetPawnComponent(IPawnComponent* p)
	{
		pawnComponent_ = p;
	}

	OMPAPI_t* GetOMPAPI()
	{
		return ompapi;
	}

	InspectorConfig GetInspectorConfig() const
	{
		return inspectorConfig;
	}

	HitchLogConfig GetHitchLogConfig() const
	{
		return hitchLogConfig;
	}

	void BeginServerTick();

	void RecordHitchSample(const Impl::String& name, long long durationUs, bool includeInTotal = true);

	void RecordHitchSample(
		const Impl::String& name,
		const std::chrono::steady_clock::time_point& start,
		bool includeInTotal = true)
	{
		RecordHitchSample(
			name,
			std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - start)
				.count(),
			includeInTotal);
	}

	void OnGCPrologue(v8::GCType type, v8::GCCallbackFlags flags);

	void OnGCEpilogue(v8::GCType type, v8::GCCallbackFlags flags);

	static Runtime& Instance()
	{
		static Runtime _Instance;
		return _Instance;
	}

private:
	ICore* core = nullptr;
	OMPAPI_t* ompapi = nullptr;
	IPawnComponent* pawnComponent_ = nullptr;

	v8::Isolate* isolate;
	helpers::CopyablePersistent<v8::Context> context;
	node::Environment* parentEnv;
	std::unique_ptr<node::MultiIsolatePlatform> platform;
	FlatHashSet<Resource*> resources;
	std::vector<ResourceInfo> resourcesInfo;
	InspectorConfig inspectorConfig;
	HitchLogConfig hitchLogConfig;
	std::vector<HitchTickStat> hitchTickStats;
	long long hitchTickTotalUs = 0;
	int hitchTickCalls = 0;
	std::chrono::steady_clock::time_point lastHitchSummaryLog {};
	std::chrono::steady_clock::time_point gcStart {};
	v8::GCType gcType = v8::kGCTypeAll;

	std::vector<Impl::String> GetNodeArgs();

	void StoreExtraNodeConfig();

	std::vector<StringView> GetResourcePathsFromconfig();

	void FlushHitchSummary();
};

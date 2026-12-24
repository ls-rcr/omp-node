#include <sstream>

#include "common.hpp"
#include "resource.hpp"
#include "runtime.hpp"
#include "api/Impl.hpp"
#include "helpers/v8.hpp"

#include "bootstrap.hpp"

namespace
{
long long DurationMs(const std::chrono::steady_clock::time_point& start)
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
			   std::chrono::steady_clock::now() - start)
		.count();
}
}

static void ResourceLoaded(const v8::FunctionCallbackInfo<v8::Value>& info)
{
	Impl::String resourceName;
	v8::Isolate* isolate = info.GetIsolate();
	v8::Local<v8::Context> ctx = isolate->GetEnteredOrMicrotaskContext();

	v8::MaybeLocal maybeVal = info[0]->ToString(ctx);
	if (maybeVal.IsEmpty())
		return;

	resourceName = *v8::String::Utf8Value(isolate, maybeVal.ToLocalChecked());

	auto foundResource = Runtime::Instance().GetResource(resourceName);
	auto resource = Resource::Get(ctx);
	if (resource && foundResource && resource->GetPath() == foundResource->GetPath())
	{
		auto startError = info[1]->BooleanValue(isolate);
		resource->Started(startError);
	}
}

static void OmpLogBridge(const v8::FunctionCallbackInfo<v8::Value>& info)
{
	v8::Isolate* isolate = info.GetIsolate();
	v8::Local<v8::Context> ctx = isolate->GetEnteredOrMicrotaskContext();
	if (ctx.IsEmpty())
	{
		ctx = isolate->GetCurrentContext();
	}

	if (ctx.IsEmpty())
	{
		auto core = Runtime::Instance().GetCore();
		if (core)
		{
			std::stringstream stream;
			stream << "[Unknown Resource] ";

			for (size_t i = 0; i < info.Length(); i++)
			{
				Impl::String arg = *v8::String::Utf8Value(isolate, info[i]);
				stream << arg;
				if (i != info.Length() - 1)
					stream << " ";
			}

			core->logLn(LogLevel::Message, "%s", stream.str().c_str());
		}
		return;
	}

	auto resource = Resource::Get(ctx);
	auto core = Runtime::Instance().GetCore();
	if (core)
	{
		std::stringstream stream;
		stream << "[" << resource->GetName() << "] ";

		for (size_t i = 0; i < info.Length(); i++)
		{
			Impl::String arg = *v8::String::Utf8Value(isolate, info[i]);
			stream << arg;
			if (i != info.Length() - 1)
				stream << " ";
		}

		core->logLn(LogLevel::Message, "%s", stream.str().c_str());
	}
}

static void SetEventHandlerFunction_(const v8::FunctionCallbackInfo<v8::Value>& info)
{
	v8::Isolate* isolate = info.GetIsolate();
	v8::Local<v8::Context> ctx = isolate->GetEnteredOrMicrotaskContext();

	v8::MaybeLocal maybeVal = info[0]->ToString(ctx);
	if (maybeVal.IsEmpty())
		return;

	auto resource = Resource::Get(ctx);
	if (resource)
	{
		v8::Local<v8::Value> function = info[0];
		if (!function->IsFunction())
			return;
		resource->SetEventHandlerFunction(function.As<v8::Function>());
	}
}

static void SetOmpNodeLibraryFunction_(const v8::FunctionCallbackInfo<v8::Value>& info)
{
	v8::Isolate* isolate = info.GetIsolate();
	v8::Local<v8::Context> ctx = isolate->GetEnteredOrMicrotaskContext();

	v8::MaybeLocal maybeVal = info[0]->ToString(ctx);
	if (maybeVal.IsEmpty())
		return;

	auto resource = Resource::Get(ctx);
	if (resource)
	{
		v8::Local<v8::Value> function = info[0];
		if (!function->IsFunction())
			return;
		resource->SetOmpNodeLibraryFunction(function.As<v8::Function>());
	}
}

Resource::Resource(Runtime* _runtime, const ResourceInfo& _resource)
	: resource(_resource)
	, runtime(_runtime)
	, isolate(_runtime->GetIsolate())
{
}

bool Resource::Start()
{
	v8::Locker locker(isolate);
	v8::Isolate::Scope isolateScope(isolate);
	v8::HandleScope handleScope(isolate);

	v8::Local<v8::ObjectTemplate> global = v8::ObjectTemplate::New(isolate);
	v8::Local<v8::Context> _context = node::NewContext(isolate, global);
	v8::Context::Scope scope(_context);

	_context->SetAlignedPointerInEmbedderData(1, this);
	context.Reset(isolate, _context);

	uvLoop = new uv_loop_t;
	uv_loop_init(uvLoop);

	nodeData = node::CreateIsolateData(isolate, uvLoop, runtime->GetPlatform());
	if (!nodeData)
	{
		return false;
	}

	std::vector<Impl::String> args { resource.entryFile };
	std::vector<Impl::String> execArgs {};
	node::EnvironmentFlags::Flags flags = (node::EnvironmentFlags::Flags)(node::EnvironmentFlags::kOwnsProcessState & node::EnvironmentFlags::kNoCreateInspector);

	env = node::CreateEnvironment(nodeData, _context, args, args, flags);

	v8::Local<v8::Object> resourceObj = v8::Object::New(isolate);
	resourceObj->Set(_context, v8::String::NewFromUtf8(isolate, "name").ToLocalChecked(), v8::String::NewFromUtf8(isolate, resource.name.c_str()).ToLocalChecked());
	resourceObj->Set(_context, v8::String::NewFromUtf8(isolate, "path").ToLocalChecked(), v8::String::NewFromUtf8(isolate, resource.path.c_str()).ToLocalChecked());
	resourceObj->Set(_context, v8::String::NewFromUtf8(isolate, "entryFile").ToLocalChecked(), v8::String::NewFromUtf8(isolate, resource.entryFile.c_str()).ToLocalChecked());

	auto inspectorConfig = Runtime::Instance().GetInspectorConfig();
	v8::Local<v8::Object> inspectorConfigObj = v8::Object::New(isolate);
	inspectorConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "enabled").ToLocalChecked(), v8::Boolean::New(isolate, inspectorConfig.enabled));
	inspectorConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "host").ToLocalChecked(), v8::String::NewFromUtf8(isolate, inspectorConfig.host.c_str()).ToLocalChecked());
	inspectorConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "port").ToLocalChecked(), v8::Int32::New(isolate, inspectorConfig.port));
	inspectorConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "wait").ToLocalChecked(), v8::Boolean::New(isolate, inspectorConfig.wait));

	auto hitchLogConfig = Runtime::Instance().GetHitchLogConfig();
	v8::Local<v8::Object> hitchLogConfigObj = v8::Object::New(isolate);
	hitchLogConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "enabled").ToLocalChecked(), v8::Boolean::New(isolate, hitchLogConfig.enabled));
	hitchLogConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "tickEnabled").ToLocalChecked(), v8::Boolean::New(isolate, hitchLogConfig.tickEnabled));
	hitchLogConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "tickWarnMs").ToLocalChecked(), v8::Int32::New(isolate, hitchLogConfig.tickWarnMs));
	hitchLogConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "promiseWarnMs").ToLocalChecked(), v8::Int32::New(isolate, hitchLogConfig.promiseWarnMs));
	hitchLogConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "listenerWarnMs").ToLocalChecked(), v8::Int32::New(isolate, hitchLogConfig.listenerWarnMs));
	hitchLogConfigObj->Set(_context, v8::String::NewFromUtf8(isolate, "repeatMs").ToLocalChecked(), v8::Int32::New(isolate, hitchLogConfig.repeatMs));

	v8::Local<v8::Object> internalOmpObj = v8::Object::New(isolate);
	for (auto group : APIManager::Instance().apiContainer)
	{
		v8::Local<v8::Object> groupObj = v8::Object::New(isolate);
		for (auto funcs : group.second)
		{
			groupObj->Set(_context, v8::String::NewFromUtf8(isolate, funcs.first.c_str()).ToLocalChecked(), v8::Function::New(_context, funcs.second).ToLocalChecked());
		}
		internalOmpObj->Set(_context, v8::String::NewFromUtf8(isolate, group.first.c_str()).ToLocalChecked(), groupObj);
	}

	for (auto group : APIManager::Instance().thirdtPartyAPIContainer)
	{
		v8::Local<v8::Object> groupObj = v8::Object::New(isolate);
		for (auto funcs : group.second)
		{
			groupObj->Set(_context, v8::String::NewFromUtf8(isolate, funcs.first.c_str()).ToLocalChecked(), v8::Function::New(_context, funcs.second).ToLocalChecked());
		}
		_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, group.first.c_str()).ToLocalChecked(), groupObj);
	}

	internalOmpObj->Set(_context, v8::String::NewFromUtf8(isolate, "voidSize").ToLocalChecked(), v8::Integer::New(isolate, sizeof(uintptr_t)));

	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__internal_omp").ToLocalChecked(), internalOmpObj);

	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__internal_resource").ToLocalChecked(), resourceObj);
	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__internal_inspectorConfig").ToLocalChecked(), inspectorConfigObj);
	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__internal_hitchLogConfig").ToLocalChecked(), hitchLogConfigObj);
	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__internal_resourceLoaded").ToLocalChecked(), v8::Function::New(_context, &ResourceLoaded).ToLocalChecked());
	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__internal_ompLogBridge").ToLocalChecked(), v8::Function::New(_context, &OmpLogBridge).ToLocalChecked());
	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__internal_setEventHandlerFunction").ToLocalChecked(), v8::Function::New(_context, &SetEventHandlerFunction_).ToLocalChecked());
	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__internal_setOmpNodeLibraryFunction").ToLocalChecked(), v8::Function::New(_context, &SetOmpNodeLibraryFunction_).ToLocalChecked());

	v8::Local<v8::Object> ompObj = v8::Object::New(isolate);
	_context->Global()->Set(_context, v8::String::NewFromUtf8(isolate, "__omp").ToLocalChecked(), ompObj);

	node::LoadEnvironment(env, bootstrap.c_str());

	asyncResource.Reset(isolate, v8::Object::New(isolate));
	asyncContext = node::EmitAsyncInit(isolate, asyncResource.Get(isolate), "OMPNodeResource");

	while (!envStarted && !startError)
	{
		runtime->Tick();
		Tick();
	}

	DispatchStartEvent(startError);

	return !startError;
}

bool Resource::Stop()
{
	v8::Locker locker(isolate);
	v8::Isolate::Scope isolateScope(isolate);
	v8::HandleScope handleScope(isolate);

	{
		v8::Context::Scope scope(GetContext());
		DispatchStopEvent();

		node::EmitAsyncDestroy(isolate, asyncContext);
		asyncResource.Reset();
	}

	node::EmitProcessBeforeExit(env);
	node::EmitProcessExit(env);

	context.Reset();

	node::Stop(env);

	node::FreeEnvironment(env);
	node::FreeIsolateData(nodeData);

	envStarted = false;

	uv_loop_close(uvLoop);
	delete uvLoop;

	return true;
}

void Resource::Started(bool error)
{
	envStarted = true;
	startError = error;
}
void Resource::Tick()
{
	v8::Locker locker(isolate);
	v8::Isolate::Scope isolateScope(isolate);
	v8::HandleScope handleScope(isolate);

	v8::Context::Scope scope(GetContext());
	node::CallbackScope callbackScope(isolate, asyncResource.Get(isolate), asyncContext);

	// Force microtask processing before and after UV loop
	const auto microtasksBeforeStart = std::chrono::steady_clock::now();
	isolate->PerformMicrotaskCheckpoint();
	runtime->RecordHitchSample("__resource_microtasks_before:" + resource.name, microtasksBeforeStart, false);

	const auto drainStart = std::chrono::steady_clock::now();
	runtime->GetPlatform()->FlushForegroundTasks(isolate);
	runtime->RecordHitchSample("__resource_platform_tasks:" + resource.name, drainStart, false);

	const auto uvStart = std::chrono::steady_clock::now();
	uv_run(uvLoop, UV_RUN_NOWAIT);
	runtime->RecordHitchSample("__resource_uv_loop:" + resource.name, uvStart, false);

	const auto microtasksAfterStart = std::chrono::steady_clock::now();
	isolate->PerformMicrotaskCheckpoint();
	runtime->RecordHitchSample("__resource_microtasks_after:" + resource.name, microtasksAfterStart, false);
}

void Resource::CallOmpNodeLibraryInitializer()
{
	V8_ISOLATE_SCOPE(isolate);

	v8::Local<v8::Function> handler = GetOmpNodeLibraryFunction();

	if (handler.IsEmpty() || !handler->IsFunction() || !handler->IsCallable())
	{
		return;
	}

	std::vector<v8::Local<v8::Value>> args_;
	args_.push_back(helpers::JSValue(isolate, startError));

	auto retn = handler->Call(context.Get(isolate), v8::Undefined(isolate), args_.size(), args_.data());
	if (retn.IsEmpty())
	{
		return;
	}
	else
	{
		auto returnValue = retn.ToLocalChecked();
		if (returnValue->IsPromise())
		{
			v8::Local<v8::Promise> promise = returnValue.As<v8::Promise>();
			while (true)
			{
				v8::Promise::PromiseState state = promise->State();
				if (state == v8::Promise::PromiseState::kPending)
				{
					Runtime::Instance().Tick();
					// Run event loop
					Tick();
				}
				else if (state == v8::Promise::PromiseState::kFulfilled)
				{
					return;
				}
				else if (state == v8::Promise::PromiseState::kRejected)
				{
					return;
				}
			}
		}

		return;
	}
}

void Resource::TickRuntimeAndCurrentResource()
{
	Runtime::Instance().Tick();
	Tick();
}

void Resource::LogSlowEventCall(
	const Impl::String& name,
	long long callDurationMs,
	int argCount)
{
	const auto hitchLogConfig = Runtime::Instance().GetHitchLogConfig();
	if (!hitchLogConfig.enabled ||
		callDurationMs < hitchLogConfig.listenerWarnMs ||
		!runtime->GetCore())
	{
		return;
	}

	if (argCount >= 0)
	{
		runtime->GetCore()->logLn(
			LogLevel::Warning,
			"[omp-node][event-call-slow] resource=%s event=%s call_ms=%lld args=%d",
			resource.name.c_str(),
			name.c_str(),
			callDurationMs,
			argCount);
	}
	else
	{
		runtime->GetCore()->logLn(
			LogLevel::Warning,
			"[omp-node][event-call-slow] resource=%s event=%s call_ms=%lld",
			resource.name.c_str(),
			name.c_str(),
			callDurationMs);
	}
}

bool Resource::WaitForPromise(
	const Impl::String& name,
	v8::Local<v8::Promise> promise,
	bool returnFalseOnFalseResult)
{
	const auto hitchLogConfig = Runtime::Instance().GetHitchLogConfig();
	const auto start = std::chrono::steady_clock::now();
	long long lastLogMs = -1;
	int loopCount = 0;
	const int maxLoops = 50000;

	if (promise->State() == v8::Promise::PromiseState::kPending)
	{
		// The microtask queue can't drain while one of its own tasks is running,
		// so waiting here would only block the server until maxLoops.
		if (v8::MicrotasksScope::IsRunningMicrotasks(isolate))
		{
			return true;
		}

		// Usually enough to settle the promise without running the event loop.
		isolate->PerformMicrotaskCheckpoint();
	}

	while (true)
	{
		v8::Promise::PromiseState state = promise->State();
		if (state == v8::Promise::PromiseState::kPending)
		{
			loopCount++;
			if (loopCount > maxLoops)
			{
				if (runtime->GetCore())
				{
					runtime->GetCore()->logLn(
						LogLevel::Warning,
						"[omp-node][promise-timeout] resource=%s event=%s waited_ms=%lld loops=%d",
						resource.name.c_str(),
						name.c_str(),
						DurationMs(start),
						loopCount);
				}
				return true;
			}

			const long long waitedMs = DurationMs(start);
			if (hitchLogConfig.enabled &&
				waitedMs >= hitchLogConfig.promiseWarnMs &&
				(lastLogMs < 0 || waitedMs - lastLogMs >= hitchLogConfig.repeatMs) &&
				runtime->GetCore())
			{
				lastLogMs = waitedMs;
				runtime->GetCore()->logLn(
					LogLevel::Warning,
					"[omp-node][promise-pending] resource=%s event=%s waited_ms=%lld loops=%d",
					resource.name.c_str(),
					name.c_str(),
					waitedMs,
					loopCount);
			}

			TickRuntimeAndCurrentResource();
		}
		else if (state == v8::Promise::PromiseState::kFulfilled)
		{
			const long long waitedMs = DurationMs(start);
			if (hitchLogConfig.enabled &&
				waitedMs >= hitchLogConfig.promiseWarnMs &&
				runtime->GetCore())
			{
				runtime->GetCore()->logLn(
					LogLevel::Warning,
					"[omp-node][promise-resolved] resource=%s event=%s waited_ms=%lld loops=%d",
					resource.name.c_str(),
					name.c_str(),
					waitedMs,
					loopCount);
			}

			v8::Local<v8::Value> value = promise->Result();
			if (returnFalseOnFalseResult && value->IsFalse())
			{
				return false;
			}

			return true;
		}
		else if (state == v8::Promise::PromiseState::kRejected)
		{
			if (hitchLogConfig.enabled && runtime->GetCore())
			{
				runtime->GetCore()->logLn(
					LogLevel::Warning,
					"[omp-node][promise-rejected] resource=%s event=%s waited_ms=%lld loops=%d",
					resource.name.c_str(),
					name.c_str(),
					DurationMs(start),
					loopCount);
			}
			return true;
		}
	}
}

bool Resource::DispatchEvent(const Impl::String& name, bool waitForPromise, OmpNodeEventBadRet badRet, const OmpNodeEventArgList& argList)
{
	V8_ISOLATE_SCOPE(isolate);

	v8::Local<v8::Function> handler = GetEventHandlerFunction();

	if ((name != "resourceStart" && startError) || handler.IsEmpty() || !handler->IsFunction() || !handler->IsCallable())
	{
		if (badRet == OmpNodeEventBadRet::None || badRet == OmpNodeEventBadRet::False)
		{
			return true;
		}
		return false;
	}

	std::vector<v8::Local<v8::Value>> args_;
	args_.push_back(helpers::JSValue(isolate, name));
	args_.push_back(helpers::JSValue(isolate, int(badRet)));

	for (int i = 0; i < argList.size; i++)
	{
		auto arg = argList.data[i];
		if (arg.type == OmpNodeEventArgType::Int32)
		{
			auto value = std::get<int32_t>(arg.value);
			args_.push_back(helpers::JSValue(isolate, value));
		}
		else if (arg.type == OmpNodeEventArgType::UInt32)
		{
			auto value = std::get<uint32_t>(arg.value);
			args_.push_back(helpers::JSValue(isolate, value));
		}
		else if (arg.type == OmpNodeEventArgType::Ptr)
		{
			auto value = std::get<VoidPtr>(arg.value);
			args_.push_back(helpers::JSValue(isolate, uintptr_t(value)));
		}
		else if (arg.type == OmpNodeEventArgType::String)
		{
			auto value = std::get<JSString>(arg.value);
			args_.push_back(helpers::JSValue(isolate, value));
		}
		else if (arg.type == OmpNodeEventArgType::Bool)
		{
			auto value = std::get<bool>(arg.value);
			args_.push_back(helpers::JSValue(isolate, value));
		}
		else if (arg.type == OmpNodeEventArgType::Float)
		{
			auto value = std::get<float>(arg.value);
			args_.push_back(helpers::JSValue(isolate, value));
		}
		else
		{
			helpers::Throw(isolate, ("Failed to convert value, this type conversion is not handled"));
			return false;
		}
	}

	const auto callStart = std::chrono::steady_clock::now();
	auto retn = handler->Call(context.Get(isolate), v8::Undefined(isolate), args_.size(), args_.data());
	const long long callDurationMs = DurationMs(callStart);
	LogSlowEventCall(name, callDurationMs, argList.size);
	if (retn.IsEmpty())
	{
		return true;
	}
	else
	{
		auto returnValue = retn.ToLocalChecked();
		if (waitForPromise && returnValue->IsPromise())
		{
			return WaitForPromise(name, returnValue.As<v8::Promise>());
		}

		return returnValue->BooleanValue(isolate);
	}
}

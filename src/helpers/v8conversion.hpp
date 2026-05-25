#pragma once
#include "v8.hpp"


nlohmann::json V8ToValue(v8::Isolate* isolate,
                         v8::Local<v8::Context> ctx,
                         v8::Local<v8::Value> value);
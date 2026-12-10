#pragma once

// Built-in model provider catalog. This is data, not transport: every entry
// names an endpoint, a default model and the API style the request builder
// understands. Keep provider secrets out of this table; only env-var names are
// stored here.

#include "core/string/ustring.h"
#include "core/templates/vector.h"

namespace agent {

struct LlmProviderInfo {
	String id;
	String label;
	String endpoint;
	String default_model;
	String key_env;
	String api_style; // "openai" or "anthropic"
	String hint;
	bool requires_key = true;
	Vector<String> models;
};

const Vector<LlmProviderInfo> &llm_provider_catalog();
const LlmProviderInfo *find_llm_provider(const String &p_id);
String infer_llm_provider_id(const String &p_endpoint);

// Settings store a base URL (`https://host/v1`), not a transport route. These
// helpers are the single place that turns it into the concrete endpoint so the
// UI, model catalog and request layer cannot disagree again.
String llm_endpoint_base(const String &p_endpoint);
String llm_chat_endpoint(const String &p_endpoint, const String &p_api_style);
String llm_models_endpoint(const String &p_endpoint);

} // namespace agent

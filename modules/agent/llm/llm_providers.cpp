#include "llm/llm_providers.h"

namespace agent {

static void _add_provider(Vector<LlmProviderInfo> &r_providers, const String &p_id, const String &p_label,
		const String &p_endpoint, const String &p_default_model, const String &p_key_env,
		const String &p_api_style, const String &p_hint, bool p_requires_key,
		const Vector<String> &p_models) {
	LlmProviderInfo provider;
	provider.id = p_id;
	provider.label = p_label;
	provider.endpoint = p_endpoint;
	provider.default_model = p_default_model;
	provider.key_env = p_key_env;
	provider.api_style = p_api_style;
	provider.hint = p_hint;
	provider.requires_key = p_requires_key;
	provider.models = p_models;
	r_providers.push_back(provider);
}

static Vector<String> _models(const char *const *p_models, int p_count) {
	Vector<String> out;
	for (int i = 0; i < p_count; i++) {
		out.push_back(String(p_models[i]));
	}
	return out;
}

const Vector<LlmProviderInfo> &llm_provider_catalog() {
	static Vector<LlmProviderInfo> providers;
	if (!providers.is_empty()) {
		return providers;
	}
	{
		static const char *models[] = { "gpt-4o", "gpt-4o-mini", "o3-mini", "o1" };
		_add_provider(providers, "openai", "OpenAI",
				"https://api.openai.com/v1/chat/completions", "gpt-4o-mini",
				"OPENAI_API_KEY", "openai",
				TTR("Official Chat Completions endpoint; tool calls and vision use the standard OpenAI protocol."),
				true, _models(models, 4));
	}
	{
		static const char *models[] = { "claude-sonnet-4-5", "claude-haiku-4-5", "claude-opus-4-1" };
		_add_provider(providers, "anthropic", "Anthropic",
				"https://api.anthropic.com/v1/messages", "claude-sonnet-4-5",
				"ANTHROPIC_API_KEY", "anthropic",
				TTR("Official Messages endpoint; tool calls use tool_use; headers and SSE events differ from OpenAI."),
				true, _models(models, 3));
	}
	{
		static const char *models[] = { "gemini-2.5-pro", "gemini-2.5-flash", "gemini-2.5-flash-lite" };
		_add_provider(providers, "gemini", "Google Gemini",
				"https://generativelanguage.googleapis.com/v1beta/openai/chat/completions", "gemini-2.5-flash",
				"GEMINI_API_KEY", "openai",
				TTR("Uses Gemini's OpenAI-compatible layer; the native generateContent protocol is not implemented."),
				true, _models(models, 3));
	}
	{
		static const char *models[] = { "deepseek-chat", "deepseek-reasoner" };
		_add_provider(providers, "deepseek", "DeepSeek",
				"https://api.deepseek.com/chat/completions", "deepseek-chat",
				"DEEPSEEK_API_KEY", "openai",
				TTR("OpenAI-compatible endpoint; switch to deepseek-chat if the reasoning model does not support tool calls."),
				true, _models(models, 2));
	}
	{
		static const char *models[] = { "moonshot-v1-8k", "moonshot-v1-32k", "moonshot-v1-128k", "kimi-k2-0711-preview" };
		_add_provider(providers, "kimi", String::utf8("Kimi（Moonshot）"),
				"https://api.moonshot.cn/v1/chat/completions", "moonshot-v1-8k",
				"MOONSHOT_API_KEY", "openai",
				TTR("OpenAI-compatible endpoint; choose a model name for long context."),
				true, _models(models, 4));
	}
	{
		static const char *models[] = { "openai/gpt-4o-mini", "anthropic/claude-sonnet-4.5", "google/gemini-2.5-pro" };
		_add_provider(providers, "openrouter", "OpenRouter",
				"https://openrouter.ai/api/v1/chat/completions", "openai/gpt-4o-mini",
				"OPENROUTER_API_KEY", "openai",
				TTR("Gateway; model IDs use the provider/model form."),
				true, _models(models, 3));
	}
	{
		static const char *models[] = { "Qwen/Qwen2.5-7B-Instruct", "Qwen/Qwen2.5-72B-Instruct", "deepseek-ai/DeepSeek-V3" };
		_add_provider(providers, "siliconflow", "SiliconFlow",
				"https://api.siliconflow.cn/v1/chat/completions", "Qwen/Qwen2.5-7B-Instruct",
				"SILICONFLOW_API_KEY", "openai",
				TTR("OpenAI-compatible endpoint; use the model ID shown in the console."),
				true, _models(models, 3));
	}
	{
		static const char *models[] = { "llama-3.3-70b-versatile", "llama-3.1-8b-instant", "mixtral-8x7b-32768" };
		_add_provider(providers, "groq", "Groq",
				"https://api.groq.com/openai/v1/chat/completions", "llama-3.3-70b-versatile",
				"GROQ_API_KEY", "openai",
				TTR("OpenAI-compatible endpoint; low-latency inference."),
				true, _models(models, 3));
	}
	{
		static const char *models[] = { "mistral-small-latest", "mistral-large-latest", "codestral-latest" };
		_add_provider(providers, "mistral", "Mistral",
				"https://api.mistral.ai/v1/chat/completions", "mistral-small-latest",
				"MISTRAL_API_KEY", "openai",
				TTR("OpenAI-compatible endpoint."),
				true, _models(models, 3));
	}
	{
		static const char *models[] = { "grok-2-latest", "grok-2-vision-latest" };
		_add_provider(providers, "xai", "xAI",
				"https://api.x.ai/v1/chat/completions", "grok-2-latest",
				"XAI_API_KEY", "openai",
				TTR("OpenAI-compatible endpoint."),
				true, _models(models, 2));
	}
	{
		static const char *models[] = { "llama3.2", "qwen2.5-coder", "deepseek-r1" };
		_add_provider(providers, "ollama", TTR("Ollama (Local)"),
				"http://127.0.0.1:11434/v1/chat/completions", "llama3.2",
				"", "openai",
				TTR("Local service; no API key needed. Run ollama serve first."),
				false, _models(models, 3));
	}
	{
		static const char *models[] = { "local-model" };
		_add_provider(providers, "lmstudio", TTR("LM Studio (Local)"),
				"http://127.0.0.1:1234/v1/chat/completions", "local-model",
				"", "openai",
				TTR("Local service; no API key needed. Start the local server in LM Studio first."),
				false, _models(models, 1));
	}
	return providers;
}

const LlmProviderInfo *find_llm_provider(const String &p_id) {
	const Vector<LlmProviderInfo> &providers = llm_provider_catalog();
	for (int i = 0; i < providers.size(); i++) {
		if (providers[i].id == p_id) {
			return &providers[i];
		}
	}
	return nullptr;
}

String infer_llm_provider_id(const String &p_endpoint) {
	const String endpoint = p_endpoint.strip_edges();
	if (endpoint.is_empty()) {
		return String("custom");
	}
	const String base = llm_endpoint_base(endpoint);
	const Vector<LlmProviderInfo> &providers = llm_provider_catalog();
	for (int i = 0; i < providers.size(); i++) {
		if (providers[i].endpoint.is_empty()) {
			continue;
		}
		const String provider_base = llm_endpoint_base(providers[i].endpoint);
		if (!provider_base.is_empty() && (base == provider_base || base.begins_with(provider_base + "/"))) {
			return providers[i].id;
		}
	}
	if (endpoint.find("openai.com") >= 0) {
		return String("openai");
	}
	if (endpoint.find("anthropic.com") >= 0) {
		return String("anthropic");
	}
	return String("custom");
}

String llm_endpoint_base(const String &p_endpoint) {
	String url = p_endpoint.strip_edges();
	while (url.ends_with("/")) {
		url = url.substr(0, url.length() - 1);
	}
	// Strip the transport route, longest suffix first. A base URL is allowed to
	// contain a path prefix (Gemini's /v1beta/openai, corporate gateways, ...),
	// so only the final route segment is removed.
	const char *suffixes[] = {
		"/chat/completions",
		"/completions",
		"/messages",
		"/responses",
		"/models",
	};
	for (const char *suffix : suffixes) {
		const String text = String::utf8(suffix);
		if (url.ends_with(text)) {
			url = url.substr(0, url.length() - text.length());
			while (url.ends_with("/")) {
				url = url.substr(0, url.length() - 1);
			}
			break;
		}
	}
	return url;
}

String llm_chat_endpoint(const String &p_endpoint, const String &p_api_style) {
	const String base = llm_endpoint_base(p_endpoint);
	if (base.is_empty()) {
		return String();
	}
	return base + (p_api_style == "anthropic" ? String::utf8("/messages") : String::utf8("/chat/completions"));
}

String llm_models_endpoint(const String &p_endpoint) {
	const String base = llm_endpoint_base(p_endpoint);
	if (base.is_empty()) {
		return String();
	}
	return base + String::utf8("/models");
}

} // namespace agent

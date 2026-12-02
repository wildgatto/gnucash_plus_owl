/********************************************************************
 * gnc-owl-ai-client.cpp -- Shared async libsoup-3.0 AI client for  *
 * GnuCash Owl Retirement Planner and Estate Continuity Tracker.    *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#include <config.h>

#include "gnc-owl-ai-client.hpp"

#include <glib.h>
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <libsoup/soup.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace gnc::owl {

using gnc::retirement::AiProvider;

namespace {

constexpr const char* kAiGroup = "OwlAI";

std::string strip_trailing_slash(std::string s)
{
    while (!s.empty() && s.back() == '/')
        s.pop_back();
    return s;
}

void apply_auth_headers(SoupMessage* msg, const AiEndpointConfig& cfg)
{
    if (!msg || cfg.api_key.empty())
        return;
    SoupMessageHeaders* hdrs = soup_message_get_request_headers(msg);
    if (!hdrs)
        return;
    if (cfg.provider == AiProvider::OpenAICompatible)
    {
        std::string bearer = "Bearer " + cfg.api_key;
        soup_message_headers_append(hdrs, "Authorization", bearer.c_str());
    }
    else if (cfg.provider == AiProvider::Gemini)
    {
        soup_message_headers_append(hdrs, "x-goog-api-key", cfg.api_key.c_str());
    }
}

struct StreamCtx
{
    std::shared_ptr<bool> alive;
    bool* streaming_flag = nullptr;
    AiProvider provider = AiProvider::Ollama;
    SoupMessage* msg = nullptr;
    GDataInputStream* data_in = nullptr;
    GCancellable* cancel = nullptr;
    AiStreamCallbacks cbs;

    ~StreamCtx()
    {
        if (data_in) g_object_unref(data_in);
        if (msg) g_object_unref(msg);
        if (cancel) g_object_unref(cancel);
    }
};

struct ModelsCtx
{
    std::shared_ptr<bool> alive;
    AiProvider provider = AiProvider::Ollama;
    SoupMessage* msg = nullptr;
    GCancellable* cancel = nullptr;
    std::function<void(std::vector<std::string>, std::string)> on_complete;

    ~ModelsCtx()
    {
        if (msg) g_object_unref(msg);
        if (cancel) g_object_unref(cancel);
    }
};

} // namespace

struct OwlAiClient::Impl
{
    SoupSession* session = nullptr;
    GCancellable* stream_cancel = nullptr;
    GCancellable* models_cancel = nullptr;
    bool streaming = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    Impl()
    {
        session = soup_session_new();
        soup_session_set_timeout(session, 600);
        soup_session_set_idle_timeout(session, 600);

    }

    ~Impl()
    {
        *alive = false;
        if (stream_cancel)
        {
            g_cancellable_cancel(stream_cancel);
            g_object_unref(stream_cancel);
            stream_cancel = nullptr;
        }
        if (models_cancel)
        {
            g_cancellable_cancel(models_cancel);
            g_object_unref(models_cancel);
            models_cancel = nullptr;
        }
        if (session)
        {
            soup_session_abort(session);
            g_object_unref(session);
            session = nullptr;
        }
    }
};

namespace {

void read_next_stream_line(StreamCtx* ctx);

void on_stream_line_ready(GObject* source, GAsyncResult* res, gpointer user_data)
{
    auto* ctx = static_cast<StreamCtx*>(user_data);
    GError* err = nullptr;
    gsize len = 0;
    gchar* raw_line = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(source), res, &len, &err);

    if (!*ctx->alive || g_cancellable_is_cancelled(ctx->cancel))
    {
        g_free(raw_line);
        if (err) g_error_free(err);
        if (*ctx->alive && ctx->streaming_flag)
            *ctx->streaming_flag = false;
        delete ctx;
        return;
    }

    if (err)
    {
        std::string msg = err->message ? err->message : "Stream read error";
        g_error_free(err);
        g_free(raw_line);
        if (ctx->streaming_flag) *ctx->streaming_flag = false;
        if (ctx->cbs.on_error)
            ctx->cbs.on_error(msg);
        delete ctx;
        return;
    }

    if (!raw_line)
    {
        if (ctx->streaming_flag) *ctx->streaming_flag = false;
        if (ctx->cbs.on_done)
            ctx->cbs.on_done();
        delete ctx;
        return;
    }

    std::string line(raw_line, len);
    g_free(raw_line);

    std::string tok = gnc::retirement::extract_ai_stream_line(ctx->provider, line);
    if (!tok.empty() && ctx->cbs.on_token)
        ctx->cbs.on_token(tok);

    read_next_stream_line(ctx);
}

void read_next_stream_line(StreamCtx* ctx)
{
    g_data_input_stream_read_line_async(
        ctx->data_in, G_PRIORITY_DEFAULT, ctx->cancel, on_stream_line_ready, ctx);
}

void on_stream_opened(GObject* source, GAsyncResult* res, gpointer user_data)
{
    auto* ctx = static_cast<StreamCtx*>(user_data);
    GError* err = nullptr;
    GInputStream* raw_in = soup_session_send_finish(SOUP_SESSION(source), res, &err);

    if (!*ctx->alive || g_cancellable_is_cancelled(ctx->cancel))
    {
        if (raw_in) g_object_unref(raw_in);
        if (err) g_error_free(err);
        if (*ctx->alive && ctx->streaming_flag)
            *ctx->streaming_flag = false;
        delete ctx;
        return;
    }

    if (err || !raw_in)
    {
        std::string emsg = (err && err->message) ? err->message : "Failed to connect to AI endpoint";
        if (err) g_error_free(err);
        if (raw_in) g_object_unref(raw_in);
        if (ctx->streaming_flag) *ctx->streaming_flag = false;
        if (ctx->cbs.on_error)
            ctx->cbs.on_error(emsg);
        delete ctx;
        return;
    }

    const guint status = soup_message_get_status(ctx->msg);
    if (status == 404 && ctx->provider == AiProvider::Ollama)
    {
        g_object_unref(raw_in);
        if (ctx->streaming_flag) *ctx->streaming_flag = false;
        if (ctx->cbs.on_error)
            ctx->cbs.on_error("Model not found on Ollama (HTTP 404). Click 'Refresh Models' to pick an installed model.");
        delete ctx;
        return;
    }
    if (status < 200 || status >= 300)
    {
        const char* reason = soup_message_get_reason_phrase(ctx->msg);
        std::string emsg = "HTTP " + std::to_string(status) + (reason ? (std::string(" ") + reason) : "");
        g_object_unref(raw_in);

        if (ctx->streaming_flag) *ctx->streaming_flag = false;
        if (ctx->cbs.on_error)
            ctx->cbs.on_error(emsg);
        delete ctx;
        return;
    }

    ctx->data_in = g_data_input_stream_new(raw_in);
    g_data_input_stream_set_newline_type(ctx->data_in, G_DATA_STREAM_NEWLINE_TYPE_ANY);
    g_object_unref(raw_in);
    read_next_stream_line(ctx);
}

void on_models_ready(GObject* source, GAsyncResult* res, gpointer user_data)
{
    auto* ctx = static_cast<ModelsCtx*>(user_data);
    GError* err = nullptr;
    GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), res, &err);

    if (!*ctx->alive || g_cancellable_is_cancelled(ctx->cancel))
    {
        if (bytes) g_bytes_unref(bytes);
        if (err) g_error_free(err);
        delete ctx;
        return;
    }

    if (err || !bytes)
    {
        std::string emsg = (err && err->message) ? err->message : "Failed to fetch model list";
        if (err) g_error_free(err);
        if (bytes) g_bytes_unref(bytes);
        if (ctx->on_complete)
            ctx->on_complete({}, emsg);
        delete ctx;
        return;
    }

    gsize len = 0;
    const auto* raw = static_cast<const char*>(g_bytes_get_data(bytes, &len));
    std::string body(raw ? raw : "", len);
    g_bytes_unref(bytes);

    const guint status = soup_message_get_status(ctx->msg);
    if (status < 200 || status >= 300)
    {
        const char* reason = soup_message_get_reason_phrase(ctx->msg);
        std::string emsg = "HTTP " + std::to_string(status) + (reason ? (std::string(" ") + reason) : "");
        if (ctx->on_complete)
            ctx->on_complete({}, emsg);
        delete ctx;
        return;
    }

    auto models = gnc::retirement::extract_ai_models_list(ctx->provider, body);
    if (ctx->on_complete)
        ctx->on_complete(std::move(models), "");
    delete ctx;
}

} // namespace

OwlAiClient::OwlAiClient() : m_impl(std::make_unique<Impl>()) {}
OwlAiClient::~OwlAiClient() = default;

std::string OwlAiClient::build_chat_url(const AiEndpointConfig& cfg, bool stream)
{
    std::string base = strip_trailing_slash(cfg.base_url);
    if (cfg.provider == AiProvider::Ollama)
    {
        if (base.size() >= 9 && base.compare(base.size() - 9, 9, "/api/chat") == 0)
            return base;
        size_t gp = base.find("/api/generate");
        if (gp != std::string::npos)
            return base.substr(0, gp) + "/api/chat";
        return base + "/api/chat";
    }
    if (cfg.provider == AiProvider::Gemini)
    {
        if (base.find(":streamGenerateContent") != std::string::npos ||
            base.find(":generateContent") != std::string::npos)
            return base;
        std::string action = stream ? ":streamGenerateContent?alt=sse" : ":generateContent";
        if ((base.size() >= 7 && base.compare(base.size() - 7, 7, "/v1beta") == 0) ||
            (base.size() >= 3 && base.compare(base.size() - 3, 3, "/v1") == 0))
            return base + "/models/" + cfg.model + action;
        return base + "/v1beta/models/" + cfg.model + action;
    }
    if (base.size() >= 17 && base.compare(base.size() - 17, 17, "/chat/completions") == 0)
        return base;
    if (base.size() >= 3 && base.compare(base.size() - 3, 3, "/v1") == 0)
        return base + "/chat/completions";
    return base + "/v1/chat/completions";
}

std::string OwlAiClient::build_models_url(const AiEndpointConfig& cfg)
{
    std::string base = strip_trailing_slash(cfg.base_url);
    if (cfg.provider == AiProvider::Ollama)
    {
        size_t pos = base.find("/api/");
        return (pos != std::string::npos ? base.substr(0, pos) : base) + "/api/tags";
    }
    if (cfg.provider == AiProvider::Gemini)
    {
        if (base.size() >= 7 && base.compare(base.size() - 7, 7, "/models") == 0)
            return base;
        if ((base.size() >= 7 && base.compare(base.size() - 7, 7, "/v1beta") == 0) ||
            (base.size() >= 3 && base.compare(base.size() - 3, 3, "/v1") == 0))
            return base + "/models";
        return base + "/v1beta/models";
    }
    size_t pos = base.find("/chat/completions");
    if (pos != std::string::npos)
        return base.substr(0, pos) + "/models";
    if (base.size() >= 3 && base.compare(base.size() - 3, 3, "/v1") == 0)
        return base + "/models";
    return base + "/v1/models";
}

void OwlAiClient::start_stream(const AiEndpointConfig& cfg,
                               const std::string& system_prompt,
                               const std::string& user_prompt,
                               AiStreamCallbacks callbacks)
{
    cancel_stream();
    m_impl->stream_cancel = g_cancellable_new();
    m_impl->streaming = true;

    const std::string url = build_chat_url(cfg, true);
    const std::string payload = gnc::retirement::build_ai_request_json(
        cfg.provider, cfg.model, system_prompt, user_prompt, true, cfg.request_cfg);

    SoupMessage* msg = soup_message_new("POST", url.c_str());
    if (!msg)
    {
        m_impl->streaming = false;
        if (callbacks.on_error)
            callbacks.on_error("Invalid AI endpoint URL: " + url);
        return;
    }

    apply_auth_headers(msg, cfg);
    GBytes* body = g_bytes_new(payload.data(), payload.size());
    soup_message_set_request_body_from_bytes(msg, "application/json", body);
    g_bytes_unref(body);

    auto* ctx = new StreamCtx();
    ctx->alive = m_impl->alive;
    ctx->streaming_flag = &m_impl->streaming;
    ctx->provider = cfg.provider;
    ctx->msg = msg; // transfers ownership
    ctx->cancel = G_CANCELLABLE(g_object_ref(m_impl->stream_cancel));
    ctx->cbs = std::move(callbacks);

    soup_session_send_async(
        m_impl->session, msg, G_PRIORITY_DEFAULT, m_impl->stream_cancel, on_stream_opened, ctx);
}

void OwlAiClient::fetch_models(const AiEndpointConfig& cfg,
                               std::function<void(std::vector<std::string>, std::string)> on_complete)
{
    cancel_models();
    m_impl->models_cancel = g_cancellable_new();

    const std::string url = build_models_url(cfg);
    SoupMessage* msg = soup_message_new("GET", url.c_str());
    if (!msg)
    {
        if (on_complete)
            on_complete({}, "Invalid models URL: " + url);
        return;
    }

    apply_auth_headers(msg, cfg);

    auto* ctx = new ModelsCtx();
    ctx->alive = m_impl->alive;
    ctx->provider = cfg.provider;
    ctx->msg = msg; // transfers ownership
    ctx->cancel = G_CANCELLABLE(g_object_ref(m_impl->models_cancel));
    ctx->on_complete = std::move(on_complete);

    soup_session_send_and_read_async(
        m_impl->session, msg, G_PRIORITY_DEFAULT, m_impl->models_cancel, on_models_ready, ctx);
}

void OwlAiClient::cancel_stream()
{
    if (m_impl->stream_cancel)
    {
        g_cancellable_cancel(m_impl->stream_cancel);
        g_object_unref(m_impl->stream_cancel);
        m_impl->stream_cancel = nullptr;
    }
    m_impl->streaming = false;
}

void OwlAiClient::cancel_models()
{
    if (m_impl->models_cancel)
    {
        g_cancellable_cancel(m_impl->models_cancel);
        g_object_unref(m_impl->models_cancel);
        m_impl->models_cancel = nullptr;
    }
}

void OwlAiClient::cancel_all()
{
    cancel_stream();
    cancel_models();
}

bool OwlAiClient::is_streaming() const noexcept
{
    return m_impl->streaming;
}

bool OwlAiClient::load_settings(AiEndpointConfig& out_cfg, const std::string& config_path)
{
    GKeyFile* kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, config_path.c_str(), G_KEY_FILE_NONE, nullptr))
    {
        g_key_file_free(kf);
        return false;
    }

    auto get_str = [&](const char* key, const std::string& def) -> std::string {
        gchar* v = g_key_file_get_string(kf, kAiGroup, key, nullptr);
        if (!v) return def;
        std::string s(v);
        g_free(v);
        return s;
    };

    GError* err = nullptr;
    int prov = g_key_file_get_integer(kf, kAiGroup, "ai_provider", &err);
    if (!err)
        out_cfg.provider = static_cast<AiProvider>(std::clamp(prov, 0, 2));
    else
        g_clear_error(&err);

    const std::string pfx = "_" + std::to_string(static_cast<int>(out_cfg.provider));
    out_cfg.base_url = get_str(("ai_url" + pfx).c_str(), get_str("ai_url", out_cfg.base_url));
    out_cfg.model = get_str(("ai_model" + pfx).c_str(), get_str("ai_model", out_cfg.model));
    out_cfg.api_key = get_str(("ai_api_key" + pfx).c_str(), get_str("ai_api_key", out_cfg.api_key));

    int mt = g_key_file_get_integer(kf, kAiGroup, "ai_max_tokens", &err);
    if (!err) out_cfg.request_cfg.max_tokens = std::clamp(mt, 256, 65536);
    else g_clear_error(&err);

    int nc = g_key_file_get_integer(kf, kAiGroup, "ai_num_ctx", &err);
    if (!err) out_cfg.request_cfg.num_ctx = std::clamp(nc, 512, 131072);
    else g_clear_error(&err);

    int tb = g_key_file_get_integer(kf, kAiGroup, "ai_thinking_budget", &err);
    if (!err) out_cfg.request_cfg.thinking_budget = std::clamp(tb, -1, 32768);
    else g_clear_error(&err);

    double temp = g_key_file_get_double(kf, kAiGroup, "ai_temperature", &err);
    if (!err) out_cfg.request_cfg.temperature = std::clamp(temp, 0.0, 2.0);
    else g_clear_error(&err);

    g_key_file_free(kf);
    return true;
}

bool OwlAiClient::save_settings(const AiEndpointConfig& cfg, const std::string& config_path)
{
    GKeyFile* kf = g_key_file_new();
    g_key_file_load_from_file(kf, config_path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);

    const int p = static_cast<int>(cfg.provider);
    const std::string pfx = "_" + std::to_string(p);
    g_key_file_set_integer(kf, kAiGroup, "ai_provider", p);
    g_key_file_set_string(kf, kAiGroup, "ai_url", cfg.base_url.c_str());
    g_key_file_set_string(kf, kAiGroup, ("ai_url" + pfx).c_str(), cfg.base_url.c_str());
    g_key_file_set_string(kf, kAiGroup, "ai_model", cfg.model.c_str());
    g_key_file_set_string(kf, kAiGroup, ("ai_model" + pfx).c_str(), cfg.model.c_str());
    g_key_file_set_string(kf, kAiGroup, "ai_api_key", cfg.api_key.c_str());
    g_key_file_set_string(kf, kAiGroup, ("ai_api_key" + pfx).c_str(), cfg.api_key.c_str());
    g_key_file_set_integer(kf, kAiGroup, "ai_max_tokens", cfg.request_cfg.max_tokens);
    g_key_file_set_integer(kf, kAiGroup, "ai_num_ctx", cfg.request_cfg.num_ctx);
    g_key_file_set_integer(kf, kAiGroup, "ai_thinking_budget", cfg.request_cfg.thinking_budget);
    g_key_file_set_double(kf, kAiGroup, "ai_temperature", cfg.request_cfg.temperature);

    if (gchar* dir = g_path_get_dirname(config_path.c_str()))
    {
        g_mkdir_with_parents(dir, 0700);
        g_free(dir);
    }

    const gboolean ok = g_key_file_save_to_file(kf, config_path.c_str(), nullptr);
    if (ok)
        g_chmod(config_path.c_str(), 0600);
    g_key_file_free(kf);
    return ok != FALSE;
}

} // namespace gnc::owl

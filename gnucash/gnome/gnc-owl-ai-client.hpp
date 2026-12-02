/********************************************************************
 * gnc-owl-ai-client.hpp -- Shared async libsoup-3.0 AI client for  *
 * GnuCash Owl Retirement Planner and Estate Continuity Tracker.    *
 *                                                                  *
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 ********************************************************************/

#ifndef GNC_OWL_AI_CLIENT_HPP
#define GNC_OWL_AI_CLIENT_HPP

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "gnc-retirement-engine.hpp"

namespace gnc::owl {

struct AiEndpointConfig
{
    gnc::retirement::AiProvider provider = gnc::retirement::AiProvider::Ollama;
    std::string base_url = "http://localhost:11434";
    std::string model = "llama3.2";
    std::string api_key;
    gnc::retirement::AiConfig request_cfg;
};

struct AiStreamCallbacks
{
    std::function<void(const std::string& token)> on_token;
    std::function<void()> on_done;
    std::function<void(const std::string& error)> on_error;
};

class OwlAiClient
{
public:
    OwlAiClient();
    ~OwlAiClient();

    OwlAiClient(const OwlAiClient&) = delete;
    OwlAiClient& operator=(const OwlAiClient&) = delete;

    void start_stream(const AiEndpointConfig& cfg,
                      const std::string& system_prompt,
                      const std::string& user_prompt,
                      AiStreamCallbacks callbacks);

    void fetch_models(const AiEndpointConfig& cfg,
                      std::function<void(std::vector<std::string> models,
                                         std::string error)> on_complete);

    void cancel_stream();
    void cancel_models();
    void cancel_all();
    bool is_streaming() const noexcept;

    static std::string build_chat_url(const AiEndpointConfig& cfg, bool stream);
    static std::string build_models_url(const AiEndpointConfig& cfg);

    // 0600-permission local config helper (keeps API keys out of .gnucash book state)
    static bool load_settings(AiEndpointConfig& out_cfg, const std::string& config_path);
    static bool save_settings(const AiEndpointConfig& cfg, const std::string& config_path);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace gnc::owl

#endif // GNC_OWL_AI_CLIENT_HPP

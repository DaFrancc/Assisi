/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/SplashConfig.hpp>

#include <Assisi/Core/ConfigReader.hpp>
#include <Assisi/Core/Logger.hpp>

#include <expected>

namespace Assisi::App
{

SplashConfig SplashConfig::Load()
{
    SplashConfig config;
    if (const std::expected<void, Core::ConfigError> read = Core::ReadConfig(kSplashConfigPath, config); !read)
    {
        if (read.error() != Core::ConfigError::Missing)
        {
            Core::Log::Warn("App: the start-up screens at '{}' cannot be read ({}), so the game starts without any.",
                            kSplashConfigPath, Core::ToString(read.error()));
        }
        return SplashConfig{};
    }
    return config;
}

} // namespace Assisi::App

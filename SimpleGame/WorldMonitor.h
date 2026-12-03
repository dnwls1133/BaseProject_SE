#pragma once
#include <filesystem>
#include <string>

namespace WorldMonitor
{
void StartBrowser(const std::filesystem::path& htmlPage);
void StopBrowser();

// Receives immutable snapshots. The worker keeps at most one pending snapshot.
void Publish(std::filesystem::path directory, std::string json);
} // namespace WorldMonitor

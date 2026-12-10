#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <carto/d3d12/device.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace carto;

std::filesystem::path sdk_compiler() {
    const std::filesystem::path root = L"C:\\Program Files (x86)\\Windows Kits\\10\\bin";
    std::error_code error;
    std::vector<std::filesystem::path> candidates;
    for (std::filesystem::directory_iterator it(root, error), end; !error && it != end; it.increment(error)) {
        const auto folder = it->path() / L"x64";
        if (std::filesystem::is_regular_file(folder / L"dxcompiler.dll", error) &&
            std::filesystem::is_regular_file(folder / L"dxil.dll", error))
            candidates.push_back(folder / L"dxcompiler.dll");
        error.clear();
    }
    if (candidates.empty()) return {};
    std::sort(candidates.begin(), candidates.end());
    return candidates.back();
}

auto compile() {
    return d3d12::compile_hlsl({"compiler-pair-test", gpu::ShaderStage::vertex, "main", "pair.hlsl",
        "float4 main(float4 p : POSITION) : SV_POSITION { return p; }", true, false});
}

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct FixtureDirectory {
    std::filesystem::path path;
    ~FixtureDirectory() {
        std::error_code ignored;
        std::filesystem::remove(path / L"dxcompiler.dll", ignored);
        std::filesystem::remove(path, ignored);
    }
};
}

int main() {
    try {
        const auto sdk = sdk_compiler();
        if (sdk.empty()) { std::cout << "SKIP: paired Windows SDK DXC unavailable\n"; return 77; }
        check(SetEnvironmentVariableW(L"CARTO_DXCOMPILER_PATH", sdk.c_str()) != 0, "set paired override");
        const auto paired = compile();
        check(static_cast<bool>(paired), paired ? "" : "paired compiler: " + paired.error().message);

        const auto name = "dxc-unpaired-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        const auto folder = std::filesystem::current_path() / name;
        check(std::filesystem::create_directory(folder), "reserve unique compiler fixture directory");
        const FixtureDirectory fixture{folder};
        const auto unpaired = folder / L"dxcompiler.dll";
        check(std::filesystem::copy_file(sdk, unpaired), "copy unpaired compiler fixture");
        check(SetEnvironmentVariableW(L"CARTO_DXCOMPILER_PATH", unpaired.c_str()) != 0,
            "set unpaired override");
        const auto explicit_failure = compile();
        check(!explicit_failure && explicit_failure.error().message.find("validator") != std::string::npos,
            "explicit unpaired override must fail visibly");

        check(SetEnvironmentVariableW(L"CARTO_DXCOMPILER_PATH", nullptr) != 0, "clear override");
        check(SetDllDirectoryW(folder.c_str()) != 0, "prioritize unpaired implicit candidate");
        const auto automatic = compile();
        check(static_cast<bool>(automatic), automatic ? "" : "automatic compiler selection: " + automatic.error().message);
        check(automatic.value().format == device::BinaryFormat::dxil && !automatic.value().bytes.empty(),
            "automatic selection produces DXIL");
        std::cout << "DXC pair selection passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

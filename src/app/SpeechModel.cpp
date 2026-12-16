#include "app/SpeechModel.hpp"

#include "core/PathText.hpp"
#include "editor/Transcriber.hpp"

#include <SDL3/SDL.h>

#include <chrono>
#include <thread>
#include <vector>

namespace tbr {

std::filesystem::path downloadedSpeechModel() {
    std::filesystem::path folder;
    if (char* pref = SDL_GetPrefPath("Squashed Bug Games", "TBR Trailer Studio")) {
        folder = pathFromUtf8(pref) / "models";
        SDL_free(pref);
    }
    if (folder.empty()) return {};
    return folder / editor::defaultSpeechModel().fileName;
}

std::filesystem::path speechModelToUse(const std::filesystem::path& chosen) {
    if (!chosen.empty()) return chosen;
    const std::filesystem::path downloaded = downloadedSpeechModel();
    if (!downloaded.empty() && editor::looksLikeSpeechModel(downloaded)) return downloaded;
    return {};
}

std::string downloadSpeechModel(ModelDownload& progress) {
    const editor::SpeechModelInfo model = editor::defaultSpeechModel();
    progress.total = model.bytes;
    progress.received = 0;
    const std::filesystem::path target = downloadedSpeechModel();
    if (target.empty()) return "the app has no folder to keep the model in";
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) return "could not make " + pathToUtf8(target.parent_path()) + ": " + ec.message();
    const std::filesystem::path partial = target.string() + ".part";
    std::filesystem::remove(partial, ec);

    const std::string out = pathToUtf8(partial);
    // -f: fail on a server error instead of saving its page; -L: follow the redirect to the file.
    const char* args[] = {"curl", "-f", "-L", "-s", "-S", "--retry", "3", "-o", out.c_str(), model.url, nullptr};
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(args));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    const std::string manual = std::string(" Download it from ") + model.url + " and choose it with \"Choose a model file\".";
    if (!process) return std::string("curl could not be started (") + SDL_GetError() + ")." + manual;

    int exitCode = 0;
    while (!SDL_WaitProcess(process, false, &exitCode)) {
        if (progress.cancel) {
            SDL_KillProcess(process, true);
            SDL_WaitProcess(process, true, &exitCode);
            SDL_DestroyProcess(process);
            std::filesystem::remove(partial, ec);
            return "canceled";
        }
        const std::uintmax_t size = std::filesystem::file_size(partial, ec);
        if (!ec) progress.received = size;
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    // What curl said, for the error message.
    std::string said;
    if (SDL_IOStream* err = SDL_GetProcessOutput(process)) {
        std::vector<char> buffer(4096);
        const std::size_t got = SDL_ReadIO(err, buffer.data(), buffer.size() - 1);
        said.assign(buffer.data(), got);
        while (!said.empty() && (said.back() == '\n' || said.back() == '\r')) said.pop_back();
    }
    SDL_DestroyProcess(process);
    if (exitCode != 0) {
        std::filesystem::remove(partial, ec);
        return "the download failed" + (said.empty() ? " (curl exit " + std::to_string(exitCode) + ")" : ": " + said) + "." + manual;
    }
    const std::uintmax_t size = std::filesystem::file_size(partial, ec);
    if (ec || size < model.bytes / 10 * 9 || !editor::looksLikeSpeechModel(partial)) {
        std::filesystem::remove(partial, ec);
        return "the downloaded file is not the whole model." + manual;
    }
    std::filesystem::rename(partial, target, ec);
    if (ec) return "could not keep the model: " + ec.message();
    progress.received = size;
    return {};
}

}  // namespace tbr

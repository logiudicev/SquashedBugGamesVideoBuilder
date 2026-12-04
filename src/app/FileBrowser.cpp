#include "app/FileBrowser.hpp"

#include "core/PathText.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace tbr {

namespace fs = std::filesystem;

namespace {

fs::path userFolder(SDL_Folder which) {
    const char* folder = SDL_GetUserFolder(which);
    return folder ? pathFromUtf8(folder) : fs::path{};
}

void copyText(char* to, std::size_t size, const std::string& text) { std::snprintf(to, size, "%s", text.c_str()); }

}  // namespace

void FileBrowser::open(Request request, Done done) {
    request_ = std::move(request);
    done_ = std::move(done);
    open_ = true;
    justOpened_ = true;
    everyFile_ = false;
    replaceAsked_.clear();
    copyText(nameText_, sizeof nameText_, request_.defaultName);

    std::vector<Place> wanted = request_.places;
    wanted.push_back({"Home", userFolder(SDL_FOLDER_HOME)});
    wanted.push_back({"Desktop", userFolder(SDL_FOLDER_DESKTOP)});
    wanted.push_back({"Videos", userFolder(SDL_FOLDER_VIDEOS)});
    wanted.push_back({"Music", userFolder(SDL_FOLDER_MUSIC)});
    wanted.push_back({"Pictures", userFolder(SDL_FOLDER_PICTURES)});
    wanted.push_back({"Downloads", userFolder(SDL_FOLDER_DOWNLOADS)});
    wanted.push_back({"Documents", userFolder(SDL_FOLDER_DOCUMENTS)});
    places_ = usefulPlaces(wanted);

    fs::path start = request_.startFolder;
    if (start.empty()) start = lastFolder_;
    if (start.empty()) start = userFolder(SDL_FOLDER_HOME);
    go(nearestFolder(start));
}

void FileBrowser::go(const fs::path& folder) {
    std::error_code ec;
    const fs::path absolute = fs::absolute(folder, ec);
    folder_ = (ec ? folder : absolute).lexically_normal();
    // "videos/" and "videos" are the same place; keep the root as it is.
    if (!folder_.has_filename() && folder_.has_parent_path() && folder_ != folder_.root_path()) folder_ = folder_.parent_path();
    error_.clear();
    entries_ = listFolder(folder_, everyFile_ ? std::vector<std::string>{} : request_.extensions, &error_);
    if (request_.mode == Mode::Folder) {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [](const FolderEntry& entry) { return !entry.folder; }), entries_.end());
    }
    selected_.clear();
    anchor_ = 0;
    copyText(pathText_, sizeof pathText_, pathToUtf8(folder_));
}

void FileBrowser::finish(std::vector<fs::path> chosen) {
    lastFolder_ = folder_;
    open_ = false;
    ImGui::CloseCurrentPopup();
    const Done done = std::move(done_);
    done_ = nullptr;
    if (done && !chosen.empty()) done(chosen);
}

void FileBrowser::accept() {
    if (request_.mode == Mode::Folder) {
        // A folder picked in the list is the answer; with none picked, the one being shown.
        if (selected_.size() == 1 && *selected_.begin() < entries_.size()) {
            finish({entries_[*selected_.begin()].path});
        } else {
            finish({folder_});
        }
        return;
    }
    if (request_.mode == Mode::SaveFile) {
        std::string name = nameText_;
        while (!name.empty() && name.back() == ' ') name.pop_back();
        if (name.empty()) {
            error_ = "Type a name for the file.";
            return;
        }
        fs::path file = pathFromUtf8(name);
        if (!file.is_absolute()) file = folder_ / file;
        std::error_code ec;
        if (fs::is_directory(file, ec)) {
            go(file);
            return;
        }
        if (!request_.extensions.empty() && !hasExtension(file, request_.extensions)) file += request_.extensions.front();
        if (!fs::is_directory(file.parent_path(), ec)) {
            error_ = "There is no folder " + pathToUtf8(file.parent_path()) + ".";
            return;
        }
        if (fs::exists(file, ec) && replaceAsked_ != file) {
            replaceAsked_ = file;
            error_ = pathToUtf8(file.filename()) + " already exists. Press Save again to replace it.";
            return;
        }
        finish({file});
        return;
    }
    std::vector<fs::path> chosen;
    for (const std::size_t index : selected_) {
        if (index >= entries_.size()) continue;
        if (entries_[index].folder) {
            if (selected_.size() == 1) {
                go(fs::path(entries_[index].path));
                return;
            }
            continue;
        }
        chosen.push_back(entries_[index].path);
    }
    if (chosen.empty()) {
        error_ = request_.mode == Mode::OpenFiles ? "Pick one or more files first." : "Pick a file first.";
        return;
    }
    finish(std::move(chosen));
}

void FileBrowser::draw() {
    if (!open_) return;
    const char* const popup = "###tbr_file_browser";
    const std::string heading = request_.title + popup;
    if (justOpened_) ImGui::OpenPopup(popup);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 size(std::min(viewport->WorkSize.x * 0.82f, 1100.0f * ImGui::GetFontSize() / 16.0f), viewport->WorkSize.y * 0.8f);
    ImGui::SetNextWindowSize(size, ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    bool stillOpen = true;
    if (!ImGui::BeginPopupModal(heading.c_str(), &stillOpen, ImGuiWindowFlags_NoSavedSettings)) {
        if (!justOpened_) open_ = false;  // closed with its own close button
        justOpened_ = false;
        return;
    }
    justOpened_ = false;
    const bool save = request_.mode == Mode::SaveFile;
    const bool many = request_.mode == Mode::OpenFiles;
    bool acceptNow = false;
    fs::path goTo;

    // Where we are: typed, pasted, or one level up.
    if (ImGui::Button("Up")) goTo = folder_.parent_path();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##folder", "Type or paste a folder", pathText_, sizeof pathText_, ImGuiInputTextFlags_EnterReturnsTrue)) {
        const fs::path typed = pathFromUtf8(pathText_);
        std::error_code ec;
        if (fs::is_directory(typed, ec)) {
            goTo = typed;
        } else if (!save && request_.mode != Mode::Folder && fs::is_regular_file(typed, ec)) {
            finish({typed});  // a whole file path was pasted: that is the answer
            ImGui::EndPopup();
            return;
        } else {
            error_ = "There is no folder " + std::string(pathText_) + ".";
        }
    }

    const float line = ImGui::GetFrameHeightWithSpacing();
    const float below = line * (save ? 2.0f : 1.0f) + ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f;
    const float placesWidth = ImGui::GetFontSize() * 10.0f;

    ImGui::BeginChild("##places", ImVec2(placesWidth, -below), ImGuiChildFlags_Borders);
    for (std::size_t index = 0; index < places_.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        if (ImGui::Selectable(places_[index].name.c_str(), places_[index].folder == folder_)) goTo = places_[index].folder;
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("##files", ImVec2(0.0f, -below), ImGuiChildFlags_Borders);
    if (entries_.empty()) {
        ImGui::TextDisabled("%s", !error_.empty() && selected_.empty() && entries_.empty() && !fs::exists(folder_) ? error_.c_str()
                                  : request_.mode == Mode::Folder ? "No folders in here." : everyFile_ || request_.extensions.empty()
                                  ? "Nothing in this folder." : "No files of this kind in this folder.");
    } else if (ImGui::BeginTable("##list", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 5.0f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(entries_.size()));
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const auto index = static_cast<std::size_t>(row);
                const FolderEntry& entry = entries_[index];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(row);
                const std::string label = entry.folder ? "[ " + entry.name + " ]" : entry.name;
                if (ImGui::Selectable(label.c_str(), selected_.contains(index), ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    const ImGuiIO& io = ImGui::GetIO();
                    if (many && io.KeyShift && !selected_.empty()) {
                        selected_.clear();
                        for (std::size_t each = std::min(anchor_, index); each <= std::max(anchor_, index); ++each) selected_.insert(each);
                    } else if (many && io.KeyCtrl) {
                        if (!selected_.erase(index)) selected_.insert(index);
                        anchor_ = index;
                    } else {
                        selected_ = {index};
                        anchor_ = index;
                    }
                    if (save && !entry.folder) copyText(nameText_, sizeof nameText_, entry.name);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        if (entry.folder) {
                            goTo = entry.path;
                        } else {
                            selected_ = {index};
                            acceptNow = true;
                        }
                    }
                }
                ImGui::PopID();
                ImGui::TableNextColumn();
                if (!entry.folder) ImGui::TextDisabled("%s", sizeLabel(entry.bytes).c_str());
            }
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();

    if (save) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Name");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        if (ImGui::InputText("##name", nameText_, sizeof nameText_, ImGuiInputTextFlags_EnterReturnsTrue)) acceptNow = true;
    }
    if (error_.empty()) {
        const std::size_t files = static_cast<std::size_t>(std::count_if(selected_.begin(), selected_.end(), [&](std::size_t index) {
            return index < entries_.size() && !entries_[index].folder;
        }));
        if (many && files > 1) {
            ImGui::TextDisabled("%zu files picked", files);
        } else if (many) {
            ImGui::TextDisabled("Ctrl+click or Shift+click picks several.");
        } else {
            ImGui::TextDisabled(" ");
        }
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s", error_.c_str());
    }

    const char* yes = save ? "Save" : request_.mode == Mode::Folder ? "Use this folder" : "Open";
    if (ImGui::Button(yes, ImVec2(ImGui::GetFontSize() * 9.0f, 0.0f))) acceptNow = true;
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel", ImVec2(ImGui::GetFontSize() * 6.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (!request_.extensions.empty() && request_.mode != Mode::Folder && !save) {
        ImGui::SameLine();
        const std::string every = std::string("Show every kind of file");
        if (ImGui::Checkbox(every.c_str(), &everyFile_)) goTo = folder_;
    }
    if (!ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Enter, false) && !selected_.empty()) acceptNow = true;

    if (!stillOpen || cancel) {
        open_ = false;
        done_ = nullptr;
        ImGui::CloseCurrentPopup();
    } else if (!goTo.empty()) {
        go(goTo);
    } else if (acceptNow) {
        accept();
    }
    ImGui::EndPopup();
}

}  // namespace tbr

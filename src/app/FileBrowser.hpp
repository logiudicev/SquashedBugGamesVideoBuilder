// The built-in file window: opening, saving and choosing folders without
// the desktop's own file window. It is what the editor shows when the
// desktop has none to offer (a bare Linux session, a missing helper), so
// File > Open can never do nothing.
#pragma once

#include "core/FolderListing.hpp"

#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace tbr {

class FileBrowser {
public:
    enum class Mode { OpenFile, OpenFiles, SaveFile, Folder };
    struct Request {
        Mode mode = Mode::OpenFile;
        std::string title;                    ///< "Open a project"
        std::string kindLabel;                ///< "Video", shown beside the "all files" switch
        std::vector<std::string> extensions;  ///< ".mp4"...; empty: every file
        std::filesystem::path startFolder;    ///< empty: where the last window was, or the home folder
        std::string defaultName;              ///< for saving
        std::vector<Place> places;            ///< extra places, listed first (the project's folder)
    };
    using Done = std::function<void(const std::vector<std::filesystem::path>&)>;

    /// Shows the window. `done` gets the chosen paths; it is not called on cancel.
    void open(Request request, Done done);
    /// Draws the window if one is open. Call once a frame.
    void draw();
    [[nodiscard]] bool isOpen() const { return open_; }
    /// True once the user has chosen something somewhere: the next window starts there.
    [[nodiscard]] bool hasLastFolder() const { return !lastFolder_.empty(); }

private:
    void go(const std::filesystem::path& folder);
    void accept();
    void finish(std::vector<std::filesystem::path> chosen);

    Request request_;
    Done done_;
    bool open_ = false;
    bool justOpened_ = false;
    std::filesystem::path folder_;
    std::filesystem::path lastFolder_;  // where the user last chose something: the next window starts there
    std::vector<FolderEntry> entries_;
    std::vector<Place> places_;
    std::string error_;
    std::set<std::size_t> selected_;
    std::size_t anchor_ = 0;
    bool everyFile_ = false;
    char pathText_[2048] = {};
    char nameText_[512] = {};
    std::filesystem::path replaceAsked_;  // saving over this file was asked about once
};

}  // namespace tbr

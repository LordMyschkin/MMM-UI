void App::readPreferences() {
    using preferences::integer;
    auto host = string(L"Host"), port = string(L"Port");
    if (!host.empty()) endpoint_.host = utf8(host);
    if (!port.empty()) endpoint_.port = utf8(port);
    for (int i = 0; i < 5; ++i) {
        auto slot = L"Server" + std::to_wstring(i);
        auto h = string((slot + L"Host").c_str()), p = string((slot + L"Port").c_str());
        if (!h.empty() && !p.empty())
            recent_.push_back({utf8(h), utf8(p), string((slot + L"Stream").c_str())});
    }
    const auto server = std::find_if(recent_.begin(), recent_.end(), [&](const Server& entry) {
        return entry.host == endpoint_.host && entry.port == endpoint_.port;
    });
    if (server != recent_.end()) streamUrl_ = server->stream;
    rememberServer();
    localMode_ = integer(L"LocalMode", 0) != 0;
    musicFolder_ = string(L"MusicFolder");
    showPath_ = integer(L"ShowPath", 0) != 0;
    showBanner_ = integer(L"ShowBanner", 0) != 0;
    bannerSeconds_ = std::clamp(integer(L"BannerSeconds", 3), 1, 30);
    askPause_ = integer(L"AskPause", 0) != 0;
    localFill_ = {integer(L"LocalAutoFill", 0) != 0, std::clamp(integer(L"LocalFillTarget", 20), 1, 500)};
    remoteFill_ = {integer(L"MpdAutoFill", 0) != 0, std::clamp(integer(L"MpdFillTarget", 20), 1, 500)};
    localStatus_.volume = std::clamp(integer(L"LocalVolume", 75), 0, 100);
    localStatus_.random = integer(L"LocalRandom", 0) != 0;
    localStatus_.repeat = integer(L"LocalRepeat", 0) != 0;
    localStatus_.consume = integer(L"LocalConsume", 0) != 0;
    for (const auto& path : preferences::list(L"LocalQueue")) {
        mpd::Track track;
        track.id = nextLocalId_++;
        track.path = utf8(path);
        track.title = utf8(local::filename(path, true));
        localQueue_.push_back(std::move(track));
    }
}

void App::savePreferences() {
    preferences::Writer writer;
    writer.string(L"Host", wide(endpoint_.host));
    writer.string(L"Port", wide(endpoint_.port));
    writer.string(L"MusicFolder", musicFolder_);
    writer.integer(L"LocalMode", localMode_);
    writer.integer(L"ShowPath", showPath_);
    writer.integer(L"ShowBanner", showBanner_);
    writer.integer(L"BannerSeconds", bannerSeconds_);
    writer.integer(L"AskPause", askPause_);
    writer.integer(L"LocalAutoFill", localFill_.enabled);
    writer.integer(L"LocalFillTarget", localFill_.target);
    writer.integer(L"MpdAutoFill", remoteFill_.enabled);
    writer.integer(L"MpdFillTarget", remoteFill_.target);
    const auto& localState = localMode_ ? status_ : localStatus_;
    writer.integer(L"LocalVolume", localState.volume);
    writer.integer(L"LocalRandom", localState.random);
    writer.integer(L"LocalRepeat", localState.repeat);
    writer.integer(L"LocalConsume", localState.consume);
    std::vector<std::wstring> paths;
    for (const auto& track : localMode_ ? queue_ : localQueue_) paths.push_back(wide(track.path));
    writer.list(L"LocalQueue", paths);
    for (size_t i = 0; i < recent_.size(); ++i) {
        auto slot = L"Server" + std::to_wstring(i);
        writer.string((slot + L"Host").c_str(), wide(recent_[i].host));
        writer.string((slot + L"Port").c_str(), wide(recent_[i].port));
        writer.string((slot + L"Stream").c_str(), recent_[i].stream);
    }
}

void App::rememberServer() {
    Server current{endpoint_.host, endpoint_.port, streamUrl_};
    std::erase_if(recent_, [&](const auto& server) { return current.host == server.host && current.port == server.port; });
    recent_.insert(recent_.begin(), std::move(current));
    if (recent_.size() > 5) recent_.resize(5);
}

void App::useServer(const Server& server) {
    outputsOpen_ = outputsLoading_ = false;
    auto entry = server;
    const auto old = Server{endpoint_.host, endpoint_.port, streamUrl_}.label();
    sessionPasswords_[old] = endpoint_.password;
    if (!localMode_) stopStream();
    endpoint_ = {entry.host, entry.port, sessionPasswords_[entry.label()]};
    streamUrl_ = entry.stream;
    rememberServer();
    if (localMode_) switchSource(false);
    else {
        worker_->discardQueued();
        ++generation_;
        ++viewRequest_;
        queue_.clear();
        items_.clear();
        folder_.clear();
        status_ = {};
        connected_ = false;
        selected_ = -1;
        scroll_ = 0;
        bannerTrack_ = -1;
        useView(View::Queue);
        notice_ = L"Verbindung wird aufgebaut …";
        enqueue([](mpd::Connection&, Response&) {});
    }
    savePreferences();
    if (settingsOpen_) loadSettingsFields();
    redraw();
}

void App::switchSource(bool local) {
    if (localMode_ == local) return;
    outputsOpen_ = outputsLoading_ = false;
    if (localMode_) {
        localStatus_ = status_;
        localStatus_.state = "stop";
        localQueue_ = std::move(queue_);
        audio_.clear();
    } else stopStream();
    worker_->discardQueued();
    ++generation_;
    ++viewRequest_;
    bannerTrack_ = -1;
    localMode_ = local;
    connected_ = local;
    queue_ = local ? std::exchange(localQueue_, {}) : std::vector<mpd::Track>{};
    status_ = local ? localStatus_ : mpd::Status{};
    items_.clear();
    folder_.clear();
    selected_ = -1;
    scroll_ = 0;
    useView(View::Queue);
    if (local) {
        notice_ = musicFolder_.empty() ? L"Musikordner in den Einstellungen auswählen" : L"Lokale Dateien";
        if (!musicFolder_.empty() && localLibrary_.empty()) scanLocal();
        else if (localFill_.enabled) fillLocal(localFill_.target, true);
    } else {
        notice_ = L"Verbindung wird aufgebaut …";
        enqueue([](mpd::Connection&, Response&) {});
    }
    savePreferences();
    redraw();
}

void App::chooseFolder() {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.GetAddressOf())))) {
        notice_ = L"Die Windows-Ordnerauswahl ist nicht verfügbar.";
        return;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(L"Lokalen Musikordner auswählen");
    ComPtr<IShellItem> initial;
    if (!musicFolder_.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(musicFolder_.c_str(), nullptr, IID_PPV_ARGS(initial.GetAddressOf()))))
        dialog->SetFolder(initial.Get());
    if (FAILED(dialog->Show(window_))) return;
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(dialog->GetResult(item.GetAddressOf())) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return;
    musicFolder_ = path;
    CoTaskMemFree(path);
    localLibrary_.clear();
    folder_.clear();
    savePreferences();
    scanLocal();
    redraw();
}

void App::scanLocal() {
    if (musicFolder_.empty()) {
        notice_ = L"Bitte zuerst einen Musikordner auswählen.";
        return;
    }
    pendingScan_ = musicFolder_;
    scanPending_ = true;
    ++scanRevision_;
    notice_ = L"Musikbibliothek wird eingelesen …";
    pollScan();
}

void App::pollScan() {
    if (scan_.valid() && scan_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            auto tracks = scan_.get();
            if (activeScan_ == scanRevision_) {
                localLibrary_ = std::move(tracks);
                std::map<std::string, const mpd::Track*> metadata;
                for (const auto& track : localLibrary_) metadata.emplace(track.path, &track);
                for (auto& queued : localMode_ ? queue_ : localQueue_) {
                    if (auto match = metadata.find(queued.path); match != metadata.end()) {
                        int id = queued.id;
                        queued = *match->second;
                        queued.id = id;
                    }
                }
                if (localMode_) {
                    notice_ = L"Lokale Bibliothek · " + std::to_wstring(localLibrary_.size()) + L" Titel";
                    if (view_ == View::Library) browse(folder_);
                    if (view_ == View::Search) search();
                    if (localFill_.enabled) fillLocal(localFill_.target, true);
                }
                redraw();
            }
        } catch (const std::exception&) {
            notice_ = L"Der Musikordner konnte nicht eingelesen werden.";
            redraw();
        }
    }
    if (scanPending_ && !scan_.valid()) {
        activeScan_ = scanRevision_.load();
        scanPending_ = false;
        scan_ = std::async(std::launch::async, [this, path = pendingScan_, revision = activeScan_] {
            return local::scan(path, utf8, scanRevision_, revision);
        });
    }
}

const mpd::Track* App::currentTrack() const {
    auto track = std::find_if(queue_.begin(), queue_.end(), [&](const auto& song) {
        return song.id >= 0 && song.id == status_.id;
    });
    return track == queue_.end() ? nullptr : &*track;
}

void App::localStatus() {
    if (!localMode_) return;
    if (audio_.valid() && (status_.state == "play" || status_.state == "pause")) {
        status_.elapsed = audio_.position();
        if (double duration = audio_.duration(); duration > 0) status_.duration = duration;
        redraw();
    }
}

void App::playLocal(int id) {
    auto found = std::find_if(queue_.begin(), queue_.end(), [id](const auto& track) { return track.id == id; });
    if (found == queue_.end()) return;
    status_.id = id;
    status_.duration = found->duration;
    status_.elapsed = 0;
    status_.state = "loading";
    if (!audio_.open(window_, wide(found->path), status_.volume / 100.0)) {
        status_.state = "stop";
        notice_ = L"Datei kann nicht geöffnet werden. Prüfe, ob Windows das Audioformat unterstützt.";
    }
    redraw();
}

void App::stepLocal(bool forward, bool ended) {
    int index = 0;
    const int current = status_.id;
    auto it = std::find_if(queue_.begin(), queue_.end(), [current](const auto& song) { return song.id == current; });
    if (it != queue_.end()) {
        index = static_cast<int>(it - queue_.begin());
        if (forward && status_.consume) { queue_.erase(it); savePreferences(); }
        else index = forward ? index + 1 : std::max(0, index - 1);
    }
    if (forward && localFill_.enabled) fillLocal(localFill_.target, false);
    if (forward && status_.random && !queue_.empty()) {
        index = static_cast<int>(std::random_device{}() % queue_.size());
        if (queue_.size() > 1 && queue_[index].id == current) index = (index + 1) % static_cast<int>(queue_.size());
    }
    if (index >= static_cast<int>(queue_.size()) && status_.repeat) index = 0;
    if (index < static_cast<int>(queue_.size())) playLocal(queue_[index].id);
    else if (ended || status_.consume) {
        audio_.clear();
        status_.state = "stop";
        status_.id = -1;
        status_.elapsed = status_.duration = 0;
        redraw();
    }
}

void App::fillLocal(int target, bool automatic) {
    const bool wasEmpty = queue_.empty();
    auto picks = pickTracks(localLibrary_, queue_, target - static_cast<int>(queue_.size()),
                            [](const auto& track) { return track.path; });
    if (picks.empty()) {
        if (!automatic && localLibrary_.empty()) notice_ = L"Die lokale Bibliothek ist leer.";
        return;
    }
    for (auto& track : picks) {
        track.id = nextLocalId_++;
        queue_.push_back(std::move(track));
    }
    savePreferences();
    if (automatic && wasEmpty) playLocal(queue_.front().id);
    redraw();
}

void App::fillRemote(int target, bool automatic) {
    nextRemoteFill_ = GetTickCount64() + 5000;
    enqueue([target, automatic](mpd::Connection& client, Response& result) {
        const auto queue = mpd::tracks(client.request("playlistinfo"));
        if (static_cast<int>(queue.size()) >= target) return;
        auto raw = client.request("listall");
        std::vector<std::string> library;
        for (const auto& line : raw) if (line.starts_with("file: ")) library.push_back(line.substr(6));
        auto picks = pickTracks(library, queue, target - static_cast<int>(queue.size()),
                                [](const auto& path) { return path; });
        if (picks.empty()) {
            if (!automatic) result.notice = L"Die MPD-Bibliothek ist leer.";
            return;
        }
        std::string batch = "command_list_begin\n";
        for (const auto& path : picks) batch += "add " + mpd::quote(path) + "\n";
        client.request(batch + "command_list_end");
        if (automatic && queue.empty()) client.request("play");
        if (!automatic) result.notice = L"Warteschlange auf " + std::to_wstring(target) + L" Titel aufgefüllt";
    });
}

void App::moveTrack(int id, int position) {
    if (!localMode_) { command("moveid " + std::to_string(id) + " " + std::to_string(position)); return; }
    auto original = std::find_if(queue_.begin(), queue_.end(), [id](const auto& track) { return track.id == id; });
    if (original == queue_.end() || position < 0 || position >= static_cast<int>(queue_.size())) return;
    auto track = std::move(*original);
    queue_.erase(original);
    queue_.insert(queue_.begin() + position, std::move(track));
    selected_ = position;
    savePreferences();
    redraw();
}

static void orderAlbum(std::vector<mpd::Track>& tracks) {
    std::sort(tracks.begin(), tracks.end(), [](const auto& a, const auto& b) {
        if (a.discNumber != b.discNumber) return a.discNumber < b.discNumber;
        if (a.trackNumber && b.trackNumber && a.trackNumber != b.trackNumber) return a.trackNumber < b.trackNumber;
        if (bool(a.trackNumber) != bool(b.trackNumber)) return a.trackNumber != 0;
        return StrCmpLogicalW(wide(a.path).c_str(), wide(b.path).c_str()) < 0;
    });
    std::unordered_set<std::string> seen;
    std::erase_if(tracks, [&](const auto& track){return !seen.insert(track.path).second;});
    if (tracks.size() > 10) tracks.resize(10);
}
void App::wholeAlbum(int row) {
    if (row < 0 || row >= static_cast<int>(queue_.size())) return;
    auto selected = queue_[row];
    if (localMode_) {
        auto folder = local::parent(wide(selected.path));
        selected = local::metadata(wide(selected.path), utf8);
        std::vector<mpd::Track> tracks;
        local::readDirectory(folder, [&](const std::wstring& path, bool directory) {
            if (!directory && local::audioFile(path)) tracks.push_back(local::metadata(path, utf8));
            return true;
        });
        if (!selected.album.empty()) {
            for (const auto& track : localLibrary_)
                if (mpd::parentFolder(track.path) != mpd::parentFolder(selected.path) && mpd::albumMatches(selected, track))
                    tracks.push_back(track);
            std::erase_if(tracks, [&](const auto& track) { return !mpd::albumMatches(selected, track); });
        }
        orderAlbum(tracks);
        if (tracks.empty()) { notice_ = L"Keine Albumtitel gefunden"; redraw(); return; }
        for (auto& track : tracks) track.id = nextLocalId_++;
        int first = tracks.front().id;
        queue_.erase(queue_.begin() + row);
        queue_.insert(queue_.begin() + row, tracks.begin(), tracks.end());
        selected_ = row;
        savePreferences();
        playLocal(first);
        return;
    }
    if (!connected_) return;
    enqueue([selected](mpd::Connection& client, Response& response) {
        auto tracks = mpd::tracks(client.request(selected.album.empty()
            ? "lsinfo " + mpd::quote(mpd::parentFolder(selected.path))
            : "find album " + mpd::quote(selected.album)));
        if (!selected.album.empty())
            std::erase_if(tracks, [&](const auto& track) { return !mpd::albumMatches(selected, track); });
        orderAlbum(tracks);
        if (tracks.empty()) { response.notice = L"Keine Albumtitel gefunden"; return; }
        auto queue = mpd::tracks(client.request("playlistinfo"));
        auto target = std::find_if(queue.begin(), queue.end(), [&](const auto& track) {
            return track.id == selected.id && track.path == selected.path;
        });
        if (target == queue.end()) return;
        auto position = std::distance(queue.begin(), target) + 1;
        std::vector<int> inserted;
        bool playing = false;
        try {
            for (const auto& track : tracks) {
                int id = -1;
                for (const auto& line : client.request("addid " + mpd::quote(track.path) + " " + std::to_string(position++))) {
                    auto [key,value] = mpd::field(line);
                    if (key == "Id" || key == "id") { id = mpd::number(value, -1); break; }
                }
                if (id < 0) throw std::runtime_error("No queue ID returned");
                inserted.push_back(id);
            }
            client.request("playid " + std::to_string(inserted.front()));
            playing = true;
            auto remaining = mpd::tracks(client.request("playlistinfo"));
            if (std::any_of(remaining.begin(), remaining.end(), [&](const auto& track){return track.id == selected.id;}))
                client.request("deleteid " + std::to_string(selected.id));
            response.notice = L"Album wird abgespielt · " + std::to_wstring(tracks.size()) + L" Titel";
        } catch (const std::exception& error) {
            if (!playing) for (int id : inserted) {
                try { client.request("deleteid " + std::to_string(id)); } catch (...) {}
            }
            response.notice = L"Whole Album: " + wide(error.what());
        }
    });
}

void App::folderMenu(int row, POINT point) {
    if (row >= 0 && (row >= static_cast<int>(items_.size()) || !items_[row].folder)) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"Sofort spielen");
    AppendMenuW(menu, MF_STRING, 2, L"Als Nächstes einreihen");
    AppendMenuW(menu, MF_STRING, 3, L"Am Ende einreihen");
    const auto selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    if (selected) addFolder(row, selected == 1 ? 2 : selected == 2 ? 1 : 0);
}

void App::requestOutputs(std::string value) {
    if (localMode_ || outputsLoading_) return;
    outputsLoading_ = true;
    const auto host = wide(endpoint_.host);
    enqueue([host, value = std::move(value)](mpd::Connection& client, Response& response) {
        response.outputs.emplace();
        if (!value.empty()) client.request(value);
        response.outputs = mpd::outputs(client, host);
    });
}

void App::outputLayout(float width, float height) {
    hits_.clear();
    const float x = width - 329, top = std::max(34.0f, height - 443);
    surface(box(x, top, 314, height - top - 69), Panel, 10, Border);
    text(L"Audioausgänge", box(x + 13, top + 8, 205, 26), 15, Accent, true);
    button(L"Schließen", box(x + 225, top + 9, 77, 25), Action::Outputs);
    if (outputsLoading_) text(L"Ausgänge werden geladen …", box(x + 13, top + 42, 285, 23), 12, Muted);
    else if (outputs_.empty()) text(L"Keine Audioausgänge verfügbar", box(x + 13, top + 42, 285, 23), 12, Muted);
    const int pageSize = std::max(1, static_cast<int>((height - top - 155) / 50));
    const int pages = std::max(1, (static_cast<int>(outputs_.size()) + pageSize - 1) / pageSize);
    outputPage_ = std::clamp(outputPage_, 0, pages - 1);
    float y = top + 72;
    if (!outputsLoading_) for (int i = outputPage_ * pageSize;
        i < (outputPage_ + 1) * pageSize && i < static_cast<int>(outputs_.size()); ++i, y += 50) {
        const auto& row = outputs_[i];
        button(wide(row.name), box(x + 13, y, 222, 23), Action::OutputToggle, row.enabled, i);
        text(row.enabled ? L"An" : L"Aus", box(x + 244, y, 54, 23), 12, Muted, false, true);
        if (!row.command.empty()) {
            bar(box(x + 16, y + 26, 219, 17), row.volume < 0 ? 0.5 : row.volume / 100.0,
                Action::OutputVolume, true, i);
            int level = slider_ && slider_->action == Action::OutputVolume && slider_->value == i
                ? std::lround(100 * sliderValue_) : row.volume;
            text(level < 0 ? L"–" : std::to_wstring(level) + L" %", box(x + 244, y + 23, 55, 22), 11, Muted, false, true);
        }
    }
    if (pages > 1 && !outputsLoading_) {
        if (outputPage_ > 0) button(L"‹", box(x + 13, height - 104, 35, 25), Action::OutputPage, false, -1);
        if (outputPage_ + 1 < pages) button(L"›", box(x + 266, height - 104, 35, 25), Action::OutputPage, false, 1);
    }
}

void App::addFolder(int row, int placement) {
    if (view_ != View::Library) return;
    if (row >= 0 && (row >= static_cast<int>(items_.size()) || !items_[row].folder)) return;
    auto path = row < 0 ? folder_ : items_[row].track.path;
    if (!localMode_) {
        if (!connected_) return;
        enqueue([path, placement](mpd::Connection& client, Response& response) {
            const auto files = mpd::tracks(client.request(path.empty() ? "listall" : "listall " + mpd::quote(path)));
            if (files.empty()) { response.notice = L"Keine Titel im Ordner"; return; }
            int position = -1;
            if (placement) for (const auto& line : client.request("status")) {
                const auto [key,value] = mpd::field(line);
                if (key == "song") { const int current = mpd::number(value, -1); if (current >= 0) position = current + 1; }
            }
            int firstId = -1;
            try {
                for (size_t offset = 0; offset < files.size(); offset += 64) {
                    std::string batch = "command_list_ok_begin\n";
                    for (size_t index = offset; index < std::min(files.size(), offset + 64); ++index) {
                        batch += "addid " + mpd::quote(files[index].path);
                        if (position >= 0) batch += " " + std::to_string(position + index);
                        batch += '\n';
                    }
                    auto result = client.request(batch + "command_list_end");
                    if (offset == 0) for (const auto& line : result) {
                        auto [key,value] = mpd::field(line);
                        if (key == "Id" || key == "id") { firstId = mpd::number(value, -1); break; }
                    }
                }
                if (placement == 2) {
                    if (firstId < 0) throw std::runtime_error("No queue ID returned");
                    client.request("playid " + std::to_string(firstId));
                }
            } catch (const std::runtime_error& error) {
                response.notice = L"Ordner möglicherweise nur teilweise eingereiht: " + wide(error.what());
                return;
            }
            response.notice = L"Ordner zur Warteschlange hinzugefügt";
        });
        return;
    }
    auto directory = path.empty() ? musicFolder_ : wide(path);
    if (directory.empty()) { notice_ = L"Bitte zuerst einen Musikordner auswählen."; return; }
    if (folderAdd_.valid()) { notice_ = L"Ein Ordner wird bereits eingelesen …"; return; }
    auto revision = folderAddRevision_.load();
    folderAdd_ = std::async(std::launch::async, [this, directory = std::move(directory), revision] {
        auto tracks = local::scan(directory, utf8, folderAddRevision_, revision);
        std::sort(tracks.begin(), tracks.end(), [](const auto& a, const auto& b) {
            return StrCmpLogicalW(wide(a.path).c_str(), wide(b.path).c_str()) < 0;
        });
        return tracks;
    });
    notice_ = L"Ordner wird eingelesen …";
}

void App::pollFolderAdd() {
    if (!folderAdd_.valid() || folderAdd_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        auto tracks = folderAdd_.get();
        auto count = tracks.size();
        if (count) {
            auto& target = localMode_ ? queue_ : localQueue_;
            target.reserve(target.size() + count);
            for (auto& track : tracks) {
                track.id = nextLocalId_++;
                target.push_back(std::move(track));
            }
            savePreferences();
        }
        notice_ = count ? std::to_wstring(count) + L" Titel zur lokalen Warteschlange hinzugefügt"
                        : L"Keine unterstützten Audiodateien in diesem Ordner gefunden.";
    } catch (const std::exception&) {
        notice_ = L"Der Ordner konnte nicht eingelesen werden.";
    }
    redraw();
}

void App::addResult(int row, Action action) {
    if (row < 0 || row >= static_cast<int>(items_.size()) || items_[row].folder) return;
    auto track = items_[row].track;
    if (localMode_) {
        track.id = nextLocalId_++;
        auto current = std::find_if(queue_.begin(), queue_.end(), [&](const auto& song) { return song.id == status_.id; });
        auto position = action == Action::AddNext ? (current == queue_.end() ? queue_.begin() : current + 1) : queue_.end();
        int id = track.id;
        queue_.insert(position, std::move(track));
        savePreferences();
        if (action == Action::AddPlay) playLocal(id);
        else notice_ = L"Titel zur Warteschlange hinzugefügt";
        redraw();
        return;
    }
    enqueue([path = track.path, action](mpd::Connection& client, Response& response) {
        std::string command = "addid " + mpd::quote(path);
        if (action == Action::AddNext) {
            for (const auto& line : client.request("status")) {
                auto [key, value] = mpd::field(line);
                if (key == "song") { command += " " + std::to_string(mpd::number<int>(value) + 1); break; }
            }
            if (command.back() == '"') command += " 0";
        }
        auto added = client.request(command);
        if (action == Action::AddPlay) {
            for (const auto& line : added) {
                auto [key, value] = mpd::field(line);
                if (key == "Id") client.request("playid " + std::to_string(mpd::number<int>(value)));
            }
        }
        response.notice = L"Titel zur Warteschlange hinzugefügt";
    });
}

void App::loadSettingsFields() {
    changingFields_ = true;
    SetWindowTextW(fields_[Host], wide(endpoint_.host).c_str());
    SetWindowTextW(fields_[Port], wide(endpoint_.port).c_str());
    SetWindowTextW(fields_[Password], wide(endpoint_.password).c_str());
    SetWindowTextW(fields_[StreamUrl], streamUrl_.c_str());
    SetWindowTextW(fields_[FillTarget], std::to_wstring(fillOptions().target).c_str());
    SetWindowTextW(fields_[BannerSeconds], std::to_wstring(bannerSeconds_).c_str());
    editingServer_ = Server{endpoint_.host, endpoint_.port, streamUrl_}.label();
    changingFields_ = false;
}

void App::showSettings() {
    settingsOpen_ = true;
    sourceMenu_ = recentMenu_ = false;
    settingsScroll_ = 0;
    draftAutoFill_ = fillOptions().enabled;
    draftPath_ = showPath_;
    draftBanner_ = showBanner_;
    draftAskPause_ = askPause_;
    ShowWindow(search_, SW_HIDE);
    loadSettingsFields();
    redraw();
}

void App::closeSettings() {
    for (auto field : fields_) ShowWindow(field, SW_HIDE);
    settingsOpen_ = recentMenu_ = false;
    if (view_ == View::Search) ShowWindow(search_, SW_SHOW);
    SetFocus(window_);
    redraw();
}

bool App::applySettings() {
    auto number = [&](Field field, int min, int max) {
        int value = mpd::number<int>(utf8(windowText(fields_[field])), -1);
        return value >= min && value <= max ? value : -1;
    };
    int target = number(FillTarget, 1, 500);
    int seconds = number(BannerSeconds, 1, 30);
    if (target < 0 || seconds < 0) {
        notice_ = L"Zielgröße 1–500 Titel und Einblenddauer 1–30 Sekunden eingeben.";
        return false;
    }
    if (!localMode_) {
        auto host = windowText(fields_[Host]);
        int port = number(Port, 1, 65535);
        if (host.empty() || host.find_first_of(L" \t\r\n") != host.npos || port < 0) {
            notice_ = L"MPD-Host und Port zwischen 1 und 65535 eingeben.";
            return false;
        }
        auto url = windowText(fields_[StreamUrl]);
        if (!url.empty() && !url.starts_with(L"http://") && !url.starts_with(L"https://")) {
            notice_ = L"Die Stream-URL muss mit http:// oder https:// beginnen.";
            return false;
        }
        auto pass = utf8(windowText(fields_[Password]));
        auto oldLabel = Server{endpoint_.host, endpoint_.port, streamUrl_}.label();
        Server server{utf8(host), std::to_string(port), url};
        if (oldLabel == server.label()) endpoint_.password = pass;
        else sessionPasswords_[oldLabel] = endpoint_.password;
        sessionPasswords_[server.label()] = pass;
        useServer(server);
    }
    fillOptions() = {draftAutoFill_, target};
    showPath_ = draftPath_;
    showBanner_ = draftBanner_;
    askPause_ = draftAskPause_;
    bannerSeconds_ = seconds;
    resize();
    savePreferences();
    if (localMode_ && localFill_.enabled) fillLocal(localFill_.target, true);
    if (!localMode_) nextRemoteFill_ = 0;
    notice_ = L"Einstellungen gespeichert";
    return true;
}

void App::settingsLayout(float w, float h) {
    float panelWidth = std::min(w - 40, 680.0f);
    float panelHeight = std::min(h - 36, 555.0f);
    float x = (w - panelWidth) / 2, y = (h - panelHeight) / 2;
    float inner = panelWidth - 40, left = x + 20;
    surface(box(0, 0, w, h), 0x0C1017);
    surface(box(x, y, panelWidth, panelHeight), Background, 12, Border);
    hits_.clear();
    text(localMode_ ? L"Einstellungen · Lokale Dateien" : L"Einstellungen · MPD-Client",
         box(left, y + 13, inner - 100, 33), 19, Text, true);
    button(L"Schließen", box(x + panelWidth - 108, y + 15, 88, 30), Action::CloseSettings);
    surface(box(left, y + 54, inner, 1), Border);

    float top = y + 64, bottom = y + panelHeight - 70;
    int content = localMode_ ? 340 : 590;
    settingsMaxScroll_ = std::max(0, content - static_cast<int>(bottom - top));
    settingsScroll_ = std::clamp(settingsScroll_, 0, settingsMaxScroll_);
    float p = top - settingsScroll_;
    target_->PushAxisAlignedClip(box(left - 2, top, inner + 4, bottom - top), D2D1_ANTIALIAS_MODE_ALIASED);
    size_t firstHit = hits_.size();
    auto label = [&](std::wstring_view value, float offset, int size = 12, bool heading = false) {
        text(value, box(left, p + offset, inner, heading ? 24 : 18), size, heading ? Text : Muted, heading);
    };
    std::array<bool, FieldCount> used{};
    auto field = [&](Field id, float dx, float offset, float width, bool enabled = true) {
        Rect rect = box(left + dx, p + offset, width, 29);
        surface(rect, Row, 6, 0x3A4A59);
        HWND edit = fields_[id];
        bool visible = !recentMenu_ && rect.top >= top && rect.bottom <= bottom;
        if (visible) {
            auto dpi = scale();
            SetWindowPos(edit, nullptr, int((rect.left + 8) * dpi), int((rect.top + 6) * dpi),
                         int((width - 16) * dpi), int(19 * dpi), SWP_NOZORDER | SWP_NOACTIVATE);
            EnableWindow(edit, enabled);
            if (!(GetWindowLongPtrW(edit, GWL_STYLE) & WS_VISIBLE)) ShowWindow(edit, SW_SHOWNA);
            used[id] = true;
        }
    };
    auto check = [&](std::wstring_view value, float offset, bool on, Action action) {
        float at = p + offset;
        surface(box(left, at + 3, 15, 15), on ? Accent : Button, 4, on ? Accent : 0x4A596A);
        if (on) surface(box(left + 4, at + 7, 7, 7), Ink, 2);
        text(value, box(left + 23, at, inner - 23, 21), 12);
        hits_.push_back({box(left, at, inner, 21), action});
    };

    float common;
    if (localMode_) {
        label(L"Lokaler Musikordner", 0, 18, true);
        label(musicFolder_.empty() ? L"Kein Ordner ausgewählt" : musicFolder_, 28);
        button(L"Ordner auswählen …", box(left, p + 53, 147, 29), Action::ChooseFolder);
        button(L"Bibliothek neu einlesen", box(left + 154, p + 53, 163, 29), Action::Rescan);
        common = 103;
    } else {
        label(L"Verbindung", 0, 18, true);
        label(L"Zuletzt verwendete MPD-Server", 25);
        button(editingServer_.empty() ? L"Benutzerdefinierte Verbindung  v" : editingServer_ + L"   v",
               box(left, p + 46, inner, 28), Action::Recent);
        label(L"MPD-Host", 80);
        text(L"Port", box(left + inner - 81, p + 80, 81, 18), 12, Muted);
        field(Host, 0, 101, inner - 90);
        field(Port, inner - 81, 101, 81);
        label(L"MPD-Passwort (nur für diese Sitzung)", 137);
        field(Password, 0, 157, inner);
        label(L"Audio auf diesem PC", 196, 18, true);
        field(StreamUrl, 0, 226, inner);
        label(L"Stream-URL für diesen Server. Leer prüft Port 8000 und OwnTone auf Port 3689.", 261, 11);
        common = 291;
    }
    label(L"Bibliothek-Zufall", common, 18, true);
    check(L"Warteschlange automatisch mit Zufallstiteln auffüllen", common + 29, draftAutoFill_, Action::AutoFill);
    label(L"Mindestens", common + 61);
    field(FillTarget, 69, common + 55, 62);
    text(L"Titel in der Warteschlange (1–500)", box(left + 141, p + common + 56, inner - 144, 27), 12, Muted);
    label(L"Bei leerer Warteschlange startet die automatische Wiedergabe.", common + 91, 11);
    label(L"Anzeige", common + 118, 18, true);
    check(L"Dateipfad unter dem Komponisten anzeigen", common + 148, draftPath_, Action::ShowPath);
    check(L"Titelwechsel am oberen Bildschirmrand einblenden", common + 173, draftBanner_, Action::Banner);
    label(L"Einblenddauer in Sekunden", common + 207);
    field(BannerSeconds, 162, common + 199, 61, draftBanner_);
    if (!localMode_) {
        label(L"Beim Beenden", common + 238, 18, true);
        check(L"Nachfragen, ob MPD pausiert werden soll", common + 265, draftAskPause_, Action::AskPause);
    }
    target_->PopAxisAlignedClip();
    for (size_t i = firstHit; i < hits_.size();) {
        auto& rect = hits_[i].bounds;
        rect.top = std::max(rect.top, top);
        rect.bottom = std::min(rect.bottom, bottom);
        if (rect.top >= rect.bottom) hits_.erase(hits_.begin() + i);
        else ++i;
    }
    for (size_t i = 0; i < fields_.size(); ++i)
        if (!used[i] && (GetWindowLongPtrW(fields_[i], GWL_STYLE) & WS_VISIBLE)) ShowWindow(fields_[i], SW_HIDE);
    if (settingsMaxScroll_ > 0) {
        auto track = box(x + panelWidth - 11, top, 5, bottom - top);
        surface(track, Panel, 3);
        float thumb = (bottom - top) * (bottom - top) / content;
        float offset = (bottom - top - thumb) * settingsScroll_ / settingsMaxScroll_;
        surface(box(track.left, top + offset, 5, thumb), 0x617181, 3);
        hits_.push_back({box(track.left - 4, top, 13, bottom - top), Action::ScrollSettings});
    }
    surface(box(left, bottom + 7, inner, 1), Border);
    button(localMode_ ? L"Einstellungen speichern" : L"Speichern und verbinden",
           box(left, bottom + 16, 171, 29), Action::SaveSettings, true);
    if (!localMode_) {
        button(L"MPD-Datenbank aktualisieren", box(left + 180, bottom + 16, 193, 29), Action::UpdateDb);
        button(L"MPD-Bibliothek prüfen", box(left + 381, bottom + 16, 155, 29), Action::CheckDb);
    }
    text(notice_, box(left, bottom + 47, inner, 16), 10, Muted);
    if (recentMenu_) {
        hits_.clear();
        float menuY = std::clamp(p + 76, top, std::max(top, bottom - 30.0f * (recent_.size() + 1) - 10));
        surface(box(left, menuY, std::min(inner, 410.0f), 30.0f * (recent_.size() + 1) + 10), Panel, 8, Border);
        button(L"Benutzerdefinierte Verbindung", box(left + 5, menuY + 5, std::min(inner, 410.0f) - 10, 26),
               Action::UseRecent, false, -1);
        for (size_t i = 0; i < recent_.size(); ++i)
            button(recent_[i].label(), box(left + 5, menuY + 35 + 30.0f * i, std::min(inner, 410.0f) - 10, 26),
                   Action::UseRecent, recent_[i].label() == editingServer_, static_cast<int>(i));
    }
}

void App::sourceLayout(float w) {
    hits_.clear();
    float x = w - 260;
    float y = 52;
    surface(box(x, y, 246, 30.0f * (recent_.size() + 4) + 28), Panel, 10, Border);
    button(L"Lokale Dateien", box(x + 7, y + 7, 232, 26), Action::LocalMode, localMode_);
    button(L"MPD-Client", box(x + 7, y + 37, 232, 26), Action::MpdMode, !localMode_);
    button(L"Musikordner auswählen …", box(x + 7, y + 67, 232, 26), Action::ChooseFolder);
    text(L"ZULETZT VERWENDETE MPD-SERVER", box(x + 10, y + 96, 226, 18), 10, Accent, true);
    for (size_t i = 0; i < recent_.size(); ++i)
        button(recent_[i].label(), box(x + 7, y + 118 + 30.0f * i, 232, 26), Action::UseRecent,
               !localMode_ && recent_[i].host == endpoint_.host && recent_[i].port == endpoint_.port, static_cast<int>(i));
    button(L"Verbindungseinstellungen …", box(x + 7, y + 118 + 30.0f * recent_.size(), 232, 26), Action::Settings);
}

void App::playStream() {
    if (streamCandidate_ >= streamCandidates_.size()) {
        stopStream();
        notice_ = L"Kein Audio-Stream erreichbar. Die Stream-URL lässt sich in den Einstellungen ändern.";
        return;
    }
    streamRequested_ = true;
    streamStarted_ = false;
    if (!audio_.open(window_, streamCandidates_[streamCandidate_], 1)) {
        stopStream();
        notice_ = L"Windows Media Foundation konnte den Stream nicht öffnen.";
    } else {
        SetTimer(window_, 5, 5500, nullptr);
        notice_ = L"Audio-Stream wird geöffnet …";
    }
    redraw();
}

void App::stopStream() {
    KillTimer(window_, 5);
    streamEnabled_ = streamStarted_ = streamRequested_ = false;
    streamCandidates_.clear();
    streamCandidate_ = 0;
    if (!localMode_) audio_.clear();
}

void App::syncStream() {
    if (localMode_ || !streamEnabled_ || !streamStarted_) return;
    if (status_.state == "play") audio_.play();
    else audio_.pause();
}

void App::audioEvent(UINT action, unsigned token) {
    if (token != audio_.token()) return;
    if (localMode_) {
        if (action == local::Failed) {
            audio_.clear();
            status_.state = "stop";
            notice_ = L"Die lokale Datei konnte nicht abgespielt werden.";
        } else if (action == local::Started) {
            if (status_.state == "pause") audio_.pause();
            else if (status_.state == "stop") audio_.stop();
            else {
                status_.state = "play";
                trackBanner();
            }
        } else if (action == local::Ended) stepLocal(true, true);
    } else if (streamRequested_) {
        if (action == local::Failed || action == local::Ended) {
            if (!streamStarted_) { ++streamCandidate_; playStream(); }
            else { stopStream(); notice_ = L"Der Audio-Stream wurde beendet."; }
        } else if (action == local::Started && !streamStarted_) {
            KillTimer(window_, 5);
            streamEnabled_ = streamStarted_ = true;
            if (streamUrl_.empty()) {
                streamUrl_ = streamCandidates_[streamCandidate_];
                rememberServer();
                savePreferences();
            }
            notice_ = L"MPD-Audio auf diesem PC aktiv";
            syncStream();
        }
    }
    redraw();
}

void App::trackBanner() {
    const auto* track = currentTrack();
    if (!track || !showBanner_ || status_.state != "play" || track->id == bannerTrack_) return;
    bannerTrack_ = track->id;
    auto caption = wide(track->title + (track->artist.empty() ? "" : " — " + track->artist));
    if (!bannerWindow_) {
        bannerWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"STATIC",
                         L"", WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE | SS_ENDELLIPSIS,
                         0, 0, 0, 0, window_, nullptr, instance_, nullptr);
    }
    if (!bannerWindow_) return;
    MONITORINFO monitor{sizeof monitor, {}, {}, 0};
    GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor);
    int w = static_cast<int>(440 * scale());
    SendMessageW(bannerWindow_, WM_SETFONT, reinterpret_cast<WPARAM>(editFont_), TRUE);
    SetWindowTextW(bannerWindow_, caption.c_str());
    SetWindowPos(bannerWindow_, HWND_TOPMOST, (monitor.rcWork.left + monitor.rcWork.right - w) / 2,
                 monitor.rcWork.top + int(18 * scale()), w, static_cast<int>(44 * scale()), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(window_, 3, bannerSeconds_ * 1000, nullptr);
}

void App::requestClose() {
    if (closingAfterPause_) return;
    if (!localMode_ && connected_ && askPause_ && status_.state == "play") {
        int choice = MessageBoxW(window_, L"MPD vor dem Beenden pausieren?", L"MMM-UI", MB_YESNOCANCEL | MB_DEFBUTTON2);
        if (choice == IDCANCEL) return;
        if (choice == IDYES) {
            closingAfterPause_ = true;
            enqueue([](mpd::Connection& client, Response& response) {
                try { client.request("pause 1"); }
                catch (const std::exception& error) { response.notice = wide(error.what()); }
                response.close = true;
            });
            SetTimer(window_, 4, 4200, nullptr);
            return;
        }
    }
    DestroyWindow(window_);
}

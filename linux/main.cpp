#include <QtWidgets>
#include <QtNetwork>
#include <QtMultimedia>
#include <QtConcurrent>
#include <QtDBus>
#include <QCollator>
#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/audioproperties.h>
#include <taglib/tfile.h>
#include <taglib/tpropertymap.h>
#include <algorithm>
#include <memory>

struct Track {
    QString path, title, artist, album, composer;
    int id = -1;
    int seconds = 0;
    QString albumArtist;
    int trackNumber = 0, discNumber = 1;
};

static QJsonObject toJson(const Track &t) {
    return {{"path",t.path},{"title",t.title},{"artist",t.artist},{"album",t.album},
            {"composer",t.composer},{"id",t.id},{"seconds",t.seconds},
            {"albumArtist",t.albumArtist},{"trackNumber",t.trackNumber},{"discNumber",t.discNumber}};
}
static Track fromJson(const QJsonObject &o) {
    Track t; t.path=o.value("path").toString(); t.title=o.value("title").toString();
    t.artist=o.value("artist").toString(); t.album=o.value("album").toString();
    t.composer=o.value("composer").toString(); t.id=o.value("id").toInt(-1);
    t.seconds=o.value("seconds").toInt(); t.albumArtist=o.value("albumArtist").toString();
    t.trackNumber=o.value("trackNumber").toInt(); t.discNumber=o.value("discNumber").toInt(1); return t;
}
static QString timeText(qint64 ms) {
    int s=qMax<qint64>(0,ms/1000); return QString("%1:%2").arg(s/60).arg(s%60,2,10,QChar('0'));
}
static QString appDir() {
    QString d=QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(d); return d;
}
static QJsonObject readJson(const QString &path) {
    QFile f(path); if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}
static void writeJson(const QString &path,const QJsonObject &object) {
    QSaveFile f(path); if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(object).toJson(QJsonDocument::Compact)); f.commit();
    }
}
static Track taggedTrack(const QString &path) {
    Track t; t.path=path; t.title=QFileInfo(path).completeBaseName();
    TagLib::FileRef ref(path.toUtf8().constData());
    if (!ref.isNull()) {
        auto str=[](const TagLib::String &s){ return QString::fromUtf8(s.to8Bit(true).c_str()); };
        if (ref.tag()) {
            if (!ref.tag()->title().isEmpty()) t.title=str(ref.tag()->title());
            t.artist=str(ref.tag()->artist()); t.album=str(ref.tag()->album()); t.trackNumber=ref.tag()->track();
        }
        if (ref.audioProperties()) t.seconds=ref.audioProperties()->lengthInSeconds();
        if (ref.file()) {
            auto props=ref.file()->properties();
            auto composers=props.value("COMPOSER");
            if (!composers.isEmpty()) t.composer=str(composers.front());
            auto albumArtists=props.value("ALBUMARTIST");
            if(!albumArtists.isEmpty()) t.albumArtist=str(albumArtists.front());
            auto discs=props.value("DISCNUMBER");
            if(!discs.isEmpty()) t.discNumber=qMax(1,str(discs.front()).section('/',0,0).toInt());
        }
    }
    return t;
}

static bool albumMatches(const Track &selected,const Track &other) {
    if(selected.album!=other.album) return false;
    if(!selected.albumArtist.isEmpty() && !other.albumArtist.isEmpty()) return selected.albumArtist==other.albumArtist;
    return QFileInfo(selected.path).path()==QFileInfo(other.path).path() ||
        (!selected.artist.isEmpty() && selected.artist==other.artist);
}
static void orderAlbum(QVector<Track> &tracks) {
    QCollator collator;collator.setNumericMode(true);
    std::sort(tracks.begin(),tracks.end(),[&](const Track &a,const Track &b){
        if(a.discNumber!=b.discNumber) return a.discNumber<b.discNumber;
        if(a.trackNumber && b.trackNumber && a.trackNumber!=b.trackNumber) return a.trackNumber<b.trackNumber;
        if(bool(a.trackNumber)!=bool(b.trackNumber)) return a.trackNumber!=0;
        return collator.compare(a.path,b.path)<0;
    });
    QSet<QString> seen;
    tracks.erase(std::remove_if(tracks.begin(),tracks.end(),[&](const Track &t){
        if(seen.contains(t.path)) return true;
        seen.insert(t.path);return false;
    }),tracks.end());
    if(tracks.size()>10) tracks.resize(10);
}

class MPD {
public:
    QString host="127.0.0.1", password;
    int port=6600;
    QString error;
    QStringList command(const QString &cmd) {
        error.clear();
        QTcpSocket socket; socket.connectToHost(host,quint16(port));
        if (!socket.waitForConnected(1200)) { error=socket.errorString(); return {}; }
        auto readLine=[&]() -> QByteArray {
            while (!socket.canReadLine() && socket.waitForReadyRead(1500)) {}
            return socket.canReadLine() ? socket.readLine().trimmed() : QByteArray();
        };
        if (!readLine().startsWith("OK MPD")) { error="MPD did not answer"; return {}; }
        auto send=[&](const QString &c) -> QStringList {
            socket.write(c.toUtf8()+"\n"); socket.waitForBytesWritten(1000);
            QStringList lines;
            for (int i=0;i<200000;++i) {
                QByteArray line=readLine();
                if (line=="OK") return lines;
                if (line.startsWith("ACK ")) { error=QString::fromUtf8(line); return {}; }
                if (line.isEmpty()) { error="MPD response timed out"; return {}; }
                lines << QString::fromUtf8(line);
            }
            error="MPD response too large"; return {};
        };
        if (!password.isEmpty()) {
            if (send("password "+quoted(password)).isEmpty() && !error.isEmpty()) return {};
        }
        error.clear(); return send(cmd);
    }
    static QString quoted(QString s) { s.replace('\\',"\\\\"); s.replace('"',"\\\""); return '"'+s+'"'; }
    static QMap<QString,QString> fields(const QStringList &lines) {
        QMap<QString,QString> m;
        for (const auto &line:lines) { int p=line.indexOf(": "); if(p>0) m[line.left(p)]=line.mid(p+2); }
        return m;
    }
    static QVector<Track> tracks(const QStringList &lines) {
        QVector<Track> out; Track t; bool has=false;
        auto flush=[&](){ if(has) out.append(t); t=Track(); has=false; };
        for (const auto &line:lines) {
            int p=line.indexOf(": "); if(p<0) continue;
            QString k=line.left(p),v=line.mid(p+2);
            if(k=="file") { flush(); has=true; t.path=v; t.title=QFileInfo(v).completeBaseName(); }
            else if(k=="directory" || k=="playlist") {flush();continue;}
            else if(!has) continue;
            else if(k=="Title") t.title=v;
            else if(k=="Artist") t.artist=v;
            else if(k=="Album") t.album=v;
            else if(k=="AlbumArtist") t.albumArtist=v;
            else if(k=="Track") t.trackNumber=v.section('/',0,0).toInt();
            else if(k=="Disc") t.discNumber=qMax(1,v.section('/',0,0).toInt());
            else if(k=="Composer") t.composer=v;
            else if(k=="Id") t.id=v.toInt();
            else if(k=="Time" || k=="duration") t.seconds=v.toDouble();
        }
        flush(); return out;
    }
};

class QueueTable : public QTableWidget {
    Q_OBJECT
public:
    explicit QueueTable(QWidget *parent=nullptr):QTableWidget(parent) {
        setColumnCount(4); setHorizontalHeaderLabels({"#","Title","Artist","Time"});
        horizontalHeader()->setSectionResizeMode(0,QHeaderView::ResizeToContents);
        horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);
        horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
        horizontalHeader()->setSectionResizeMode(3,QHeaderView::ResizeToContents);
        setSelectionBehavior(SelectRows); setSelectionMode(SingleSelection);
        setEditTriggers(NoEditTriggers); setShowGrid(false); verticalHeader()->hide();
        setDragEnabled(true); setAcceptDrops(true); viewport()->setAcceptDrops(true);
        setDragDropMode(InternalMove); setDefaultDropAction(Qt::MoveAction);
    }
signals:
    void moveRequested(int from,int to);
protected:
    void dropEvent(QDropEvent *e) override {
        int from=currentRow(),to=indexAt(e->position().toPoint()).row();
        if(to<0) to=rowCount()-1;
        e->acceptProposedAction();
        if(from>=0 && to>=0 && from!=to) emit moveRequested(from,to);
    }
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow() {
        setWindowTitle("MMM-UI Linux"); resize(1080,690); setMinimumSize(770,490);
        QString settingsPath=appDir()+"/settings.json";
        settings=readJson(settingsPath);
        if(settings.isEmpty()) {
            QJsonObject legacy=readJson(QDir::homePath()+"/.config/a-mpd/settings.json");
            if(!legacy.value("Host").toString().isEmpty()) {
                settings["mode"]="mpd";
                settings["host"]=legacy.value("Host");
                settings["port"]=legacy.value("Port").toInt(6600);
                settings["fillTarget"]=legacy.value("FillTarget").toInt(20);
                settings["autoFill"]=legacy.value("AutoFillEnabled").toBool(false);
                settings["showPath"]=legacy.value("ShowFilePath").toBool(false);
                settings["askPause"]=legacy.value("AskPauseOnExit").toBool(false);
            }
        }
        mode=settings.value("mode").toString("local");
        musicFolder=settings.value("musicFolder").toString(QDir::homePath()+"/Music");
        mpd.host=settings.value("host").toString("127.0.0.1"); mpd.port=settings.value("port").toInt(6600);
        // Keep the MPD password in memory for this session only.
        fillTarget=settings.value("fillTarget").toInt(20); autoFill=settings.value("autoFill").toBool(false);
        showPath=settings.value("showPath").toBool(false); askPause=settings.value("askPause").toBool(false);
        showTrackNotification=settings.value("showTrackNotification").toBool(false);
        mpdStreamEnabled=settings.value("mpdStreamEnabled").toBool(false);
        mpdStreamUrl=settings.value("mpdStreamUrl").toString();
        streamUrls=settings.value("streamUrls").toObject();
        const QString initialEndpoint=mpd.host+":"+QString::number(mpd.port);
        if(!streamUrls.contains(initialEndpoint)) {
            streamUrls[initialEndpoint]=mpdStreamUrl;
        } else mpdStreamUrl=streamUrls.value(initialEndpoint).toString();
        trackNotificationDuration=qBound(1,settings.value("trackNotificationDuration").toInt(3),30);
        randomPlay=settings.value("randomPlay").toBool(false);repeat=settings.value("repeat").toBool(false);
        consume=settings.value("consume").toBool(false);
        recent=settings.value("recent").toArray();
        player=new QMediaPlayer(this); audio=new QAudioOutput(this); player->setAudioOutput(audio);
        audio->setVolume(float(settings.value("volume").toDouble(0.8)));
        createUi(); createTray(); createMenus(); connectSignals();
        {QSignalBlocker a(randomCheck),b(repeatCheck),c(consumeCheck);
         randomCheck->setChecked(randomPlay);repeatCheck->setChecked(repeat);consumeCheck->setChecked(consume);}
        loadLocalState(); scanLocal(false); refreshMode();
        poll=new QTimer(this); poll->setInterval(3000);
        connect(poll,&QTimer::timeout,this,[this]{ if(mode=="mpd") refreshMPD(); else maybeFill(); });
        poll->start();
    }
    QString playbackState() const { return mode=="local" ?
        (player->playbackState()==QMediaPlayer::PlayingState?"Playing":
         player->playbackState()==QMediaPlayer::PausedState?"Paused":"Stopped") :
        (mpdState=="play"?"Playing":mpdState=="pause"?"Paused":"Stopped"); }
    Track current() const { return currentIndex>=0&&currentIndex<queue.size()?queue[currentIndex]:Track(); }
public slots:
    void playPause() {
        if(mode=="mpd") { mpd.command(mpdState=="play"?"pause 1":mpdState=="pause"?"pause 0":"play"); refreshMPD(); return; }
        if(player->playbackState()==QMediaPlayer::PlayingState) player->pause();
        else if(currentIndex>=0 && player->source().isValid()) player->play();
        else if(currentIndex>=0) playRow(currentIndex);
        else if(!queue.isEmpty()) playRow(0);
        updateNow();
    }
    void next() {
        if(mode=="mpd") { stopStream();mpd.command("next"); refreshMPD(); return; }
        int nextIndex=currentIndex+1;
        if(consume && currentIndex>=0 && currentIndex<queue.size()) {queue.removeAt(currentIndex);nextIndex=currentIndex;}
        if(randomPlay && !queue.isEmpty()) nextIndex=QRandomGenerator::global()->bounded(queue.size());
        if(nextIndex>=queue.size()) nextIndex=repeat && !queue.isEmpty()?0:-1;
        if(nextIndex<0) {player->stop();currentIndex=-1;updateNow();}
        else playRow(nextIndex);
    }
    void previous() { if(mode=="mpd") { stopStream();mpd.command("previous"); refreshMPD(); } else playRow(qMax(0,currentIndex-1)); }
    void stopPlayback() { if(mode=="mpd") { mpd.command("stop"); refreshMPD(); } else { player->stop(); updateNow(); } }
    void showWindow() { showNormal(); raise(); activateWindow(); }
private:
    QJsonObject settings,streamUrls; QJsonArray recent;
    QString mode,musicFolder,browserPath,searchText,mpdStreamUrl,activeStreamUrl;
    MPD mpd; QMediaPlayer *player; QAudioOutput *audio; QTimer *poll;
    QVector<Track> queue,localQueue,library,results,browserTracks;
    QStringList browserFolders,mpdFiles;
    int currentIndex=-1,localIndex=-1,fillTarget=20,trackNotificationDuration=3;
    bool autoFill=false,showPath=false,askPause=false,showTrackNotification=false,mpdStreamEnabled=false,streamReachable=false,randomPlay=false,repeat=false,consume=false,loading=false;
    qint64 streamRetryAfter=0;
    qint64 lastStreamProbe=0;
    qint64 lastStreamDiscovery=0;
    QString streamProbeKey;
    QString streamDiscoveryKey;
    QString mpdState="stop";
    QFutureWatcher<QVector<Track>> *scanWatcher=nullptr;
    QWidget *central; QStackedWidget *pages; QueueTable *queueTable;
    QTableWidget *libraryTable,*searchTable;
    QLabel *modeLabel,*titleLabel,*subtitleLabel,*composerLabel,*pathLabel,*timeLabel,*queueCount,*statusLabel,*libraryHeader;
    QPushButton *playButton,*streamButton,*fillButton,*autoButton,*outputsButton;
    QCheckBox *randomCheck,*repeatCheck,*consumeCheck;
    QSlider *progress,*volume;
    QLineEdit *searchEdit;
    QSystemTrayIcon *tray;
    QAction *trayPlay;

    void createUi() {
        central=new QWidget; setCentralWidget(central);
        auto *root=new QVBoxLayout(central); root->setContentsMargins(12,8,12,7); root->setSpacing(7);
        auto *header=new QHBoxLayout; auto *brand=new QLabel("▶  MMM-UI Linux"); brand->setObjectName("brand");
        header->addWidget(brand); header->addStretch();
        auto *modeButton=new QPushButton; modeLabel=new QLabel;
        modeButton->setObjectName("modeButton"); modeButton->setLayout(new QHBoxLayout);
        modeButton->layout()->setContentsMargins(10,2,10,2); modeButton->layout()->addWidget(modeLabel);
        auto *sourceMenu=new QMenu(modeButton);
        modeButton->setMenu(sourceMenu);
        connect(sourceMenu,&QMenu::aboutToShow,this,[this,sourceMenu]{
            sourceMenu->clear();
            sourceMenu->addAction("Local Files",this,[this]{switchMode("local");});
            sourceMenu->addAction("MPD Client",this,[this]{switchMode("mpd");});
            if(!recent.isEmpty()) sourceMenu->addSeparator();
            for(int i=0;i<5 && i<recent.size();++i) {
                const QString endpoint=recent.at(i).toString();
                if(!endpoint.isEmpty()) {
                    sourceMenu->addAction("MPD · "+endpoint,this,[this,endpoint]{useRecentServer(endpoint);});
                }
            }
        });
        header->addWidget(modeButton); root->addLayout(header);
        auto *now=new QFrame; now->setObjectName("now"); auto *nowLayout=new QVBoxLayout(now);
        nowLayout->setContentsMargins(13,7,13,5); nowLayout->setSpacing(2);
        auto *top=new QHBoxLayout; auto *label=new QLabel("●  NOW PLAYING"); label->setObjectName("accent");
        top->addWidget(label); top->addStretch(); nowLayout->addLayout(top);
        auto *main=new QHBoxLayout; auto *text=new QVBoxLayout; text->setSpacing(1);
        titleLabel=new QLabel("No track selected"); titleLabel->setObjectName("title");
        subtitleLabel=new QLabel; composerLabel=new QLabel; pathLabel=new QLabel;
        composerLabel->setObjectName("accent"); pathLabel->setObjectName("muted");
        for(auto *w:{titleLabel,subtitleLabel,composerLabel,pathLabel}) { w->setTextInteractionFlags(Qt::TextSelectableByMouse); text->addWidget(w); }
        main->addLayout(text,1);
        auto button=[&](const QString &name,const QString &tooltip,auto fn) {
            auto *b=new QPushButton(name); b->setToolTip(tooltip); b->setFixedSize(36,34);
            connect(b,&QPushButton::clicked,this,fn); main->addWidget(b); return b;
        };
        button("◀◀","Previous",[this]{previous();}); button("■","Stop",[this]{stopPlayback();});
        playButton=button("▶","Play/Pause",[this]{playPause();}); playButton->setObjectName("play");
        button("▶▶","Next",[this]{next();});
        streamButton=button("♪","Configure a reachable stream URL in Settings",[this]{
            if(mode!="mpd" || !streamReachable) return;
            mpdStreamEnabled=!mpdStreamEnabled;
            if(mpdStreamEnabled) syncStream(); else stopStream();
            saveSettings();updateStreamButton();
        });
        nowLayout->addLayout(main);
        auto *seek=new QHBoxLayout; timeLabel=new QLabel("0:00 / 0:00");
        progress=new QSlider(Qt::Horizontal); progress->setRange(0,1000); progress->setTracking(false);
        seek->addWidget(timeLabel); seek->addWidget(progress,1); nowLayout->addLayout(seek); root->addWidget(now);
        auto *content=new QHBoxLayout; content->setSpacing(8); pages=new QStackedWidget;
        queueTable=new QueueTable; libraryTable=table(); searchTable=table();
        auto *queuePage=new QWidget; auto *ql=new QVBoxLayout(queuePage); ql->setContentsMargins(9,7,9,7);
        auto *qh=new QHBoxLayout; queueCount=new QLabel("Queue"); queueCount->setObjectName("section");
        auto *clear=new QPushButton("Clear queue"); connect(clear,&QPushButton::clicked,this,[this]{ clearQueue(); });
        qh->addWidget(queueCount); qh->addStretch(); qh->addWidget(clear); ql->addLayout(qh); ql->addWidget(queueTable);
        auto *libPage=new QWidget; auto *ll=new QVBoxLayout(libPage); ll->setContentsMargins(9,7,9,7);
        auto *lh=new QHBoxLayout; auto *back=new QPushButton("← Back");
        connect(back,&QPushButton::clicked,this,[this]{ browse(QFileInfo(browserPath).path()=="."?"":QFileInfo(browserPath).path()); });
        libraryHeader=new QLabel("Library"); libraryHeader->setObjectName("section");
        auto *addFolder=new QPushButton("Add folder"); connect(addFolder,&QPushButton::clicked,this,[this]{ addFolderToQueue(browserPath); });
        auto *refresh=new QPushButton("Refresh"); connect(refresh,&QPushButton::clicked,this,[this]{ browse(browserPath); });
        lh->addWidget(back); lh->addWidget(libraryHeader,1); lh->addWidget(addFolder); lh->addWidget(refresh);
        ll->addLayout(lh); ll->addWidget(libraryTable);
        auto *searchPage=new QWidget; auto *sl=new QVBoxLayout(searchPage); sl->setContentsMargins(9,7,9,7);
        auto *sh=new QHBoxLayout; searchEdit=new QLineEdit; searchEdit->setPlaceholderText("Search title, artist, album or composer");
        auto *find=new QPushButton("Search"); connect(find,&QPushButton::clicked,this,[this]{ search(); });
        connect(searchEdit,&QLineEdit::returnPressed,this,[this]{ search(); });
        sh->addWidget(searchEdit,1); sh->addWidget(find); sl->addLayout(sh); sl->addWidget(searchTable);
        pages->addWidget(queuePage); pages->addWidget(libPage); pages->addWidget(searchPage);
        content->addWidget(pages,1);
        auto *side=new QFrame; side->setObjectName("side"); side->setFixedWidth(215);
        auto *s=new QVBoxLayout(side); s->setContentsMargins(12,12,12,12); s->setSpacing(8);
        auto nav=[&](const QString &name,int index) { auto *b=new QPushButton(name); b->setObjectName("nav");
            connect(b,&QPushButton::clicked,this,[this,index]{ pages->setCurrentIndex(index); if(index==1) browse(browserPath); }); s->addWidget(b); };
        nav("Queue",0); nav("Library",1); nav("Search",2); s->addSpacing(15);
        s->addWidget(new QLabel("VOLUME")); volume=new QSlider(Qt::Horizontal);
        volume->setRange(0,100); volume->setValue(int(audio->volume()*100)); s->addWidget(volume);
        s->addSpacing(12); s->addWidget(new QLabel("LIBRARY SHUFFLE"));
        autoButton=new QPushButton; connect(autoButton,&QPushButton::clicked,this,[this]{autoFill=!autoFill; saveSettings(); updateNow(); maybeFill();});
        s->addWidget(autoButton); fillButton=new QPushButton("Fill to 200 random tracks");
        connect(fillButton,&QPushButton::clicked,this,[this]{ fillTo(200); }); s->addWidget(fillButton);
        randomCheck=new QCheckBox("Random playback");repeatCheck=new QCheckBox("Repeat queue");
        consumeCheck=new QCheckBox("Consume played tracks");
        for(auto *check:{randomCheck,repeatCheck,consumeCheck}) s->addWidget(check);
        connect(randomCheck,&QCheckBox::toggled,this,[this](bool on){randomPlay=on; if(mode=="mpd")mpd.command(QString("random %1").arg(on?1:0));saveSettings();});
        connect(repeatCheck,&QCheckBox::toggled,this,[this](bool on){repeat=on; if(mode=="mpd")mpd.command(QString("repeat %1").arg(on?1:0));saveSettings();});
        connect(consumeCheck,&QCheckBox::toggled,this,[this](bool on){consume=on; if(mode=="mpd")mpd.command(QString("consume %1").arg(on?1:0));saveSettings();});
        s->addStretch();
        outputsButton=new QPushButton("Audio Outputs ▾");
        connect(outputsButton,&QPushButton::clicked,this,[this]{showOutputs();});
        s->addWidget(outputsButton);
        auto *settingsButton=new QPushButton("Settings…");
        connect(settingsButton,&QPushButton::clicked,this,[this]{ showSettings(); }); s->addWidget(settingsButton);
        content->addWidget(side); root->addLayout(content,1);
        statusLabel=new QLabel("Ready"); statusLabel->setObjectName("muted"); root->addWidget(statusLabel);
        setStyleSheet(R"(QWidget { background:#10151d; color:#eef2f5; font-size:12px; }
            QFrame#now { background:#233347; border:1px solid #3d5146; border-radius:10px; }
            QLabel { background:transparent; border:0; }
            QFrame#side { background:#1a222e; border:1px solid #303b49; border-radius:10px; }
            QStackedWidget { background:#1a222e; border:1px solid #303b49; border-radius:10px; }
            QLabel#brand { font-size:19px; font-weight:bold; color:#b8f36b; }
            QLabel#title { font-size:20px; font-weight:bold; }
            QLabel#section { font-size:16px; font-weight:bold; }
            QLabel#accent { color:#b8f36b; }
            QLabel#muted { color:#99a8b6; }
            QPushButton { background:#263443; border:1px solid #3a4a59; border-radius:7px; padding:5px 8px; }
            QPushButton:hover { background:#34495d; }
            QPushButton#play { background:#b8f36b; color:#172316; font-weight:bold; }
            QPushButton#nav { text-align:left; padding:8px; }
            QLineEdit,QComboBox,QSpinBox { background:#263443; border:1px solid #3a4a59; border-radius:5px; padding:5px; }
            QTableWidget { background:#1a222e; alternate-background-color:#212c3a; border:0; selection-background-color:#375542; }
            QHeaderView::section { background:#263443; padding:5px; border:0; }
            QMenu { background:#1a222e; }
            QScrollBar:vertical { background:#1a222e; width:9px; } QScrollBar::handle:vertical { background:#526070; border-radius:4px; }
        )");
    }
    QTableWidget *table() {
        auto *t=new QTableWidget; t->setColumnCount(3); t->setHorizontalHeaderLabels({"Title / Folder","Artist","Time"});
        t->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
        t->horizontalHeader()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
        t->horizontalHeader()->setSectionResizeMode(2,QHeaderView::ResizeToContents);
        t->verticalHeader()->hide(); t->setSelectionBehavior(QAbstractItemView::SelectRows);
        t->setSelectionMode(QAbstractItemView::SingleSelection); t->setEditTriggers(QAbstractItemView::NoEditTriggers);
        t->setAlternatingRowColors(true); t->setShowGrid(false); t->setContextMenuPolicy(Qt::CustomContextMenu); return t;
    }
    void createTray() {
        QPixmap image(24,24); image.fill(Qt::transparent); QPainter p(&image); p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen); p.setBrush(QColor("#b8f36b")); p.drawRoundedRect(QRectF(1,1,22,22),5,5);
        p.setPen(QPen(QColor("#172316"),2)); p.drawLine(13,5,13,16); p.drawLine(13,5,19,7);
        p.setBrush(QColor("#172316")); p.drawEllipse(QRectF(7,14,7,5)); p.end();
        tray=new QSystemTrayIcon(QIcon(image),this); auto *m=new QMenu(this);
        m->addAction("Show Window",this,&MainWindow::showWindow);
        m->addSeparator(); trayPlay=m->addAction("Play/Pause",this,&MainWindow::playPause);
        m->addAction("Previous",this,&MainWindow::previous);
        m->addAction("Next",this,&MainWindow::next);
        m->addAction("Stop",this,&MainWindow::stopPlayback);
        m->addSeparator(); m->addAction("Quit",this,[this]{ closeCompletely(); });
        tray->setContextMenu(m); tray->setToolTip("MMM-UI Linux"); tray->show();
        connect(tray,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason r){
            if(r==QSystemTrayIcon::Trigger || r==QSystemTrayIcon::DoubleClick) showWindow();
        });
    }
    void createMenus() {
        auto *file=menuBar()->addMenu("MMM-UI");
        file->addAction("Local Files",this,[this]{switchMode("local");});
        file->addAction("MPD Client",this,[this]{switchMode("mpd");});
        file->addSeparator(); file->addAction("Settings…",this,[this]{showSettings();});
        file->addAction("Minimize to Tray",this,[this]{hide();});
        file->addSeparator(); file->addAction("Quit",this,[this]{closeCompletely();});
        auto *play=menuBar()->addMenu("Playback");
        play->addAction("Play/Pause",QKeySequence(Qt::Key_Space),this,&MainWindow::playPause);
        play->addAction("Previous",QKeySequence("Ctrl+Left"),this,&MainWindow::previous);
        play->addAction("Next",QKeySequence("Ctrl+Right"),this,&MainWindow::next);
        play->addAction("Stop",this,&MainWindow::stopPlayback);
        auto *help=menuBar()->addMenu("Help");
        help->addAction("About MMM-UI Linux",this,[this]{ QMessageBox::about(this,"About MMM-UI Linux",
            "MMM-UI Linux 0.1.0-13 · native Qt music player\n\nLocal folders, MPD and OwnTone, individual audio outputs, "
            "recursive folder queueing, infinite shuffle, tray and media controls."); });
    }
    void connectSignals() {
        connect(queueTable,&QueueTable::cellDoubleClicked,this,[this](int row,int){playRow(row);});
        queueTable->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(queueTable,&QWidget::customContextMenuRequested,this,[this](QPoint point){
            int row=queueTable->rowAt(point.y());
            if(row<0) return;
            QMenu menu;
            const auto selected=queue.value(row);
            menu.addAction("Whole Album",this,[this,row,selected]{
                if(mode=="mpd") {
                    auto found=std::find_if(queue.begin(),queue.end(),[&](const Track &t){return t.id==selected.id && t.path==selected.path;});
                    if(found!=queue.end()) playWholeAlbum(std::distance(queue.begin(),found));
                } else if(row<queue.size() && queue[row].path==selected.path) playWholeAlbum(row);
            });
            menu.exec(queueTable->viewport()->mapToGlobal(point));
        });
        connect(queueTable,&QueueTable::moveRequested,this,[this](int from,int to){moveRow(from,to);});
        connect(player,&QMediaPlayer::mediaStatusChanged,this,[this](QMediaPlayer::MediaStatus s){
            if(mode=="local" && s==QMediaPlayer::EndOfMedia) next();
            if(mode=="mpd" && s==QMediaPlayer::EndOfMedia && !activeStreamUrl.isEmpty()) {
                activeStreamUrl.clear(); streamRetryAfter=QDateTime::currentMSecsSinceEpoch()+1000;
            }
        });
        connect(player,&QMediaPlayer::positionChanged,this,[this](qint64 p){ if(mode=="local") {
            if(!progress->isSliderDown()) progress->setValue(int(p/1000));
            timeLabel->setText(timeText(p)+" / "+timeText(player->duration()));
        }});
        connect(player,&QMediaPlayer::durationChanged,this,[this](qint64 d){ if(mode=="local") progress->setMaximum(qMax(1,int(d/1000))); });
        connect(player,&QMediaPlayer::playbackStateChanged,this,[this]{ updateNow(); });
        connect(player,&QMediaPlayer::errorOccurred,this,[this](QMediaPlayer::Error,const QString &message){
            statusLabel->setText((mode=="mpd"?"MPD stream: ":"Playback: ")+message);
            if(mode=="mpd" && !activeStreamUrl.isEmpty()) {
                activeStreamUrl.clear(); streamRetryAfter=QDateTime::currentMSecsSinceEpoch()+10000;
                streamReachable=false;lastStreamProbe=0;updateStreamButton();
            }
        });
        connect(progress,&QSlider::sliderReleased,this,[this]{ if(mode=="local") player->setPosition(qint64(progress->value())*1000);
            else { stopStream();mpd.command("seekcur "+QString::number(progress->value())); refreshMPD(); } });
        connect(volume,&QSlider::valueChanged,this,[this](int v){ if(mode=="local") audio->setVolume(v/100.0f);
            else mpd.command("setvol "+QString::number(v)); });
        connect(libraryTable,&QTableWidget::cellDoubleClicked,this,[this](int row,int){
            if(row<browserFolders.size()) browse(browserFolders[row]); else addTrack(browserTracks.value(row-browserFolders.size()),true);
        });
        connect(searchTable,&QTableWidget::cellDoubleClicked,this,[this](int row,int){addTrack(results.value(row),true);});
        connect(libraryTable,&QWidget::customContextMenuRequested,this,[this](QPoint pos){
            int row=libraryTable->rowAt(pos.y()); if(row<0) return;
            QMenu m;
            if(mode=="mpd" && row<browserFolders.size()) {
                const QString folder=browserFolders[row];
                m.addAction("Play Now",this,[this,folder]{addFolderToQueue(folder,true,true);});
                m.addAction("Queue Next",this,[this,folder]{addFolderToQueue(folder,true);});
                m.addAction("Add to End",this,[this,folder]{addFolderToQueue(folder);});
                m.exec(libraryTable->viewport()->mapToGlobal(pos));return;
            }
            m.addAction("Play next",this,[this,row]{ if(row<browserFolders.size()) addFolderToQueue(browserFolders[row],true);
                else addTrack(browserTracks.value(row-browserFolders.size()),true); });
            m.addAction("Add to queue",this,[this,row]{ if(row<browserFolders.size()) addFolderToQueue(browserFolders[row]);
                else addTrack(browserTracks.value(row-browserFolders.size()),false); });
            m.exec(libraryTable->viewport()->mapToGlobal(pos));
        });
        connect(searchTable,&QWidget::customContextMenuRequested,this,[this](QPoint pos){
            int row=searchTable->rowAt(pos.y()); if(row<0) return;
            QMenu m; m.addAction("Play next",this,[this,row]{addTrack(results.value(row),true);});
            m.addAction("Add to queue",this,[this,row]{addTrack(results.value(row),false);});
            m.exec(searchTable->viewport()->mapToGlobal(pos));
        });
    }
    void saveSettings() {
        settings["mode"]=mode; settings["musicFolder"]=musicFolder; settings["host"]=mpd.host;
        settings["port"]=mpd.port;
        settings.remove("password");
        settings["fillTarget"]=fillTarget; settings["autoFill"]=autoFill;
        settings["showPath"]=showPath; settings["askPause"]=askPause;
        settings["showTrackNotification"]=showTrackNotification;
        settings["mpdStreamEnabled"]=mpdStreamEnabled;
        settings["mpdStreamUrl"]=mpdStreamUrl;
        streamUrls[mpd.host+":"+QString::number(mpd.port)]=mpdStreamUrl.trimmed();
        settings["streamUrls"]=streamUrls;
        settings["trackNotificationDuration"]=trackNotificationDuration;
        settings["randomPlay"]=randomPlay;settings["repeat"]=repeat;settings["consume"]=consume;
        settings["volume"]=audio->volume(); settings["recent"]=recent;
        writeJson(appDir()+"/settings.json",settings);
    }
    void saveLocal() {
        QJsonArray a; for(const auto &t:localQueue) a.append(toJson(t));
        writeJson(appDir()+"/local-queue.json",{{"queue",a},{"index",localIndex}});
    }
    void loadLocalState() {
        auto o=readJson(appDir()+"/local-queue.json");
        for(auto v:o.value("queue").toArray()) localQueue.append(fromJson(v.toObject()));
        localIndex=o.value("index").toInt(-1);
        if(mode=="local") {queue=localQueue;currentIndex=localIndex;}
    }
    void stopStream() {
        if(!activeStreamUrl.isEmpty() || player->source().isValid()) {
            player->stop();player->setSource(QUrl());
        }
        activeStreamUrl.clear();streamRetryAfter=0;
    }
    void updateStreamButton() {
        if(!streamButton) return;
        streamButton->setVisible(mode=="mpd");
        streamButton->setEnabled(mode=="mpd" && streamReachable);
        streamButton->setText(mpdStreamEnabled?"♫":"♪");
        streamButton->setToolTip(!streamReachable?"Configure a reachable stream URL in Settings":
            mpdStreamEnabled?"Stop audio on this computer":"Play audio on this computer");
    }
    void probeStream(bool force=false) {
        if(mode!="mpd") {streamReachable=false;updateStreamButton();return;}
        QString address=mpdStreamUrl.trimmed();
        if(address.isEmpty()) {
            streamReachable=false;stopStream();updateStreamButton();discoverStream();return;
        }
        QUrl url(address,QUrl::StrictMode);
        if(!url.isValid() || (url.scheme()!="http" && url.scheme()!="https") || url.host().isEmpty()) {
            streamReachable=false;stopStream();updateStreamButton();return;
        }
        const QString key=mpd.host+":"+QString::number(mpd.port)+"|"+address;
        qint64 now=QDateTime::currentMSecsSinceEpoch();
        if(!force && key==streamProbeKey && now-lastStreamProbe<15000) return;
        if(key!=streamProbeKey) streamReachable=false;
        streamProbeKey=key;lastStreamProbe=now;updateStreamButton();
        auto *socket=new QTcpSocket(this);
        connect(socket,&QTcpSocket::connected,this,[this,socket,key]{
            if(key==streamProbeKey && mode=="mpd") {streamReachable=true;updateStreamButton();syncStream();}
            socket->deleteLater();
        });
        connect(socket,&QTcpSocket::errorOccurred,this,[this,socket,key](QAbstractSocket::SocketError){
            if(key==streamProbeKey && mode=="mpd") {streamReachable=false;stopStream();updateStreamButton();}
            socket->deleteLater();
        });
        QTimer::singleShot(2500,socket,[this,socket,key]{
            if(socket->state()==QAbstractSocket::ConnectingState) {
                socket->abort();
                if(key==streamProbeKey && mode=="mpd") {streamReachable=false;stopStream();updateStreamButton();}
                socket->deleteLater();
            }
        });
        socket->connectToHost(url.host(),quint16(url.port(url.scheme()=="https"?443:80)));
    }
    void discoverStream() {
        const QString endpoint=mpd.host+":"+QString::number(mpd.port);
        const qint64 now=QDateTime::currentMSecsSinceEpoch();
        if(endpoint==streamDiscoveryKey && now-lastStreamDiscovery<60000) return;
        streamDiscoveryKey=endpoint;lastStreamDiscovery=now;
        QUrl mpdURL;mpdURL.setScheme("http");mpdURL.setHost(mpd.host);mpdURL.setPort(8000);mpdURL.setPath("/");
        QUrl ownToneURL;ownToneURL.setScheme("http");ownToneURL.setHost(mpd.host);
        ownToneURL.setPort(3689);ownToneURL.setPath("/stream.mp3");
        tryStreamCandidate(endpoint,{mpdURL.toString(),ownToneURL.toString()},0);
    }
    void tryStreamCandidate(const QString &endpoint,const QStringList &candidates,int index) {
        if(index>=candidates.size() || mode!="mpd" || !mpdStreamUrl.isEmpty()) return;
        auto *manager=new QNetworkAccessManager(this);
        QNetworkRequest request(QUrl(candidates[index]));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        auto *reply=manager->get(request);
        auto done=std::make_shared<bool>(false);
        auto finish=[this,manager,reply,done,endpoint,candidates,index](bool available) {
            if(*done) return;
            *done=true;
            reply->abort();manager->deleteLater();
            if(mode!="mpd" || endpoint!=mpd.host+":"+QString::number(mpd.port) || !mpdStreamUrl.isEmpty()) return;
            if(available) {
                mpdStreamUrl=candidates[index];streamUrls[endpoint]=mpdStreamUrl;
                saveSettings();statusLabel->setText("Found stream: "+mpdStreamUrl);probeStream(true);
            } else tryStreamCandidate(endpoint,candidates,index+1);
        };
        connect(reply,&QNetworkReply::metaDataChanged,this,[reply,finish]{
            int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            QString type=reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
            finish(status>=200 && status<300 && !type.startsWith("text/") &&
                   !type.contains("html") && !type.contains("json"));
        });
        connect(reply,&QNetworkReply::finished,this,[finish]{finish(false);});
        QTimer::singleShot(3500,reply,[finish]{finish(false);});
    }
    void syncStream() {
        if(mode!="mpd" || !mpdStreamEnabled || !streamReachable || mpdState!="play") {stopStream();return;}
        QString address=mpdStreamUrl.trimmed();
        QUrl url(address,QUrl::StrictMode);
        if(!url.isValid() || (url.scheme()!="http" && url.scheme()!="https") || url.host().isEmpty()) {
            stopStream();statusLabel->setText("MPD stream: enter a valid HTTP or HTTPS URL in Settings");return;
        }
        if(activeStreamUrl==address) return;
        if(QDateTime::currentMSecsSinceEpoch()<streamRetryAfter) return;
        player->stop();player->setSource(QUrl());
        activeStreamUrl=address;
        player->setSource(url);player->play();
    }
    void rememberServer(const QString &endpoint) {
        QJsonArray next{endpoint};
        for(const auto &item:recent) {
            if(item.toString()!=endpoint && next.size()<5) next.append(item);
        }
        recent=next;
    }
    void useRecentServer(const QString &endpoint) {
        const int colon=endpoint.lastIndexOf(':');
        bool validPort=false;
        const int port=endpoint.mid(colon+1).toInt(&validPort);
        if(colon<=0 || !validPort || port<1 || port>65535) return;
        const QString previous=mpd.host+":"+QString::number(mpd.port);
        streamUrls[previous]=mpdStreamUrl;
        if(endpoint!=previous) {
            if(mode=="mpd") stopStream();
            mpd.host=endpoint.left(colon);
            mpd.port=port;
            mpd.password.clear();
            mpdFiles.clear();
            mpdStreamUrl=streamUrls.value(endpoint).toString();
            mpdState="stop";
            streamReachable=false;
            if(mode=="mpd") {queue.clear();currentIndex=-1;updateNow();}
        }
        rememberServer(endpoint);
        if(mode!="mpd") switchMode("mpd");
        else {saveSettings();refreshMode();pages->setCurrentIndex(0);}
    }
    void switchMode(const QString &nextMode) {
        if(mode==nextMode) return;
        if(mode=="local") { localQueue=queue; localIndex=currentIndex; saveLocal(); player->stop(); }
        else stopStream();
        mode=nextMode; currentIndex=-1; browserPath.clear();
        if(mode=="mpd") probeStream(true); else {streamReachable=false;updateStreamButton();}
        if(mode=="local") {queue=localQueue;currentIndex=localIndex;}
        else {queue.clear();refreshMPD();}
        saveSettings(); refreshMode(); pages->setCurrentIndex(0);
    }
    void showOutputs() {
        if(mode!="mpd") return;
        const QString host=mpd.host;
        const int port=mpd.port;
        struct Output { QString id,name,plugin,command; bool enabled=false,volumeAttribute=false; int volume=-1; };
        QVector<Output> outputs;
        const auto lines=mpd.command("outputs");
        if(!mpd.error.isEmpty()) {statusLabel->setText(mpd.error);return;}
        for(const auto &line:lines) {
            const int separator=line.indexOf(": ");
            if(separator<0) continue;
            const QString key=line.left(separator).toLower(),value=line.mid(separator+2);
            if(key=="outputid") {bool valid=false;value.toUInt(&valid);if(valid) {outputs.append(Output{});outputs.last().id=value;}continue;}
            if(outputs.isEmpty()) continue;
            auto &output=outputs.last();
            if(key=="outputname") output.name=value;
            else if(key=="plugin") output.plugin=value;
            else if(key=="outputenabled") output.enabled=value=="1";
            else if(key=="volume" || key=="outputvolume" || (key=="attribute" && value.startsWith("volume="))) {
                bool valid=false;
                const int volume=(key=="attribute"?value.mid(7):value).toInt(&valid);
                if(valid && volume>=0 && volume<=100) {output.volume=volume;output.volumeAttribute=key=="attribute";}
            }
        }
        const auto commands=mpd.command("commands");
        const bool ownTone=commands.contains("command: outputvolume");
        bool needFallback=false;
        for(auto &output:outputs) {
            if(ownTone && output.plugin!="httpd") {
                output.command="outputvolume "+output.id;
                needFallback|=output.volume<0;
            } else if(output.volumeAttribute && commands.contains("command: outputset")) {
                output.command="outputset "+output.id+" volume";
            }
        }
        if(needFallback) {
            QUrl url;url.setScheme("http");url.setHost(host);url.setPort(3689);url.setPath("/api/outputs");
            QNetworkAccessManager network;
            QNetworkRequest request(url);
            request.setTransferTimeout(2500);
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
            auto *reply=network.get(request);
            QEventLoop wait;
            connect(reply,&QNetworkReply::finished,&wait,&QEventLoop::quit);
            QTimer::singleShot(3000,&wait,&QEventLoop::quit);
            wait.exec(QEventLoop::ExcludeUserInputEvents);
            if(reply->isFinished() && reply->error()==QNetworkReply::NoError) {
                const auto data=QJsonDocument::fromJson(reply->readAll()).object().value("outputs").toArray();
                for(auto &output:outputs) {
                    if(output.volume>=0 || output.command.isEmpty()) continue;
                    if(std::count_if(outputs.begin(),outputs.end(),[&](const auto &row){return row.name==output.name;})!=1) continue;
                    int matches=0,value=-1;
                    for(const auto &entry:data) {
                        const auto row=entry.toObject();
                        if(row.value("name").toString()==output.name) {++matches;value=row.value("volume").toInt(-1);}
                    }
                    if(matches==1 && value>=0 && value<=100) output.volume=value;
                }
            }
            if(!reply->isFinished()) reply->abort();
        }
        if(mode!="mpd" || mpd.host!=host || mpd.port!=port) return;
        QMenu menu(this);
        auto *action=new QWidgetAction(&menu);
        auto *body=new QWidget;
        auto *form=new QVBoxLayout(body);
        if(outputs.isEmpty()) form->addWidget(new QLabel("No audio outputs reported."));
        for(const auto &output:outputs) {
            auto *enabled=new QCheckBox(output.name);
            enabled->setChecked(output.enabled);
            form->addWidget(enabled);
            connect(enabled,&QCheckBox::toggled,&menu,[this,enabled,output](bool on){
                mpd.command(QString(on?"enableoutput ":"disableoutput ")+output.id);
                if(!mpd.error.isEmpty()) {statusLabel->setText(mpd.error);QSignalBlocker block(enabled);enabled->setChecked(!on);}
            });
            if(output.command.isEmpty()) continue;
            auto *row=new QHBoxLayout;
            auto *slider=new QSlider(Qt::Horizontal);
            auto *value=new QLabel(output.volume<0?"—":QString::number(output.volume)+"%");
            slider->setRange(0,100);slider->setValue(output.volume<0?50:output.volume);
            slider->setMinimumWidth(170);
            slider->setAccessibleName("Volume for "+output.name);
            row->addWidget(slider);row->addWidget(value);form->addLayout(row);
            auto *commitTimer=new QTimer(slider);
            commitTimer->setSingleShot(true);
            auto commit=[this,slider,output]{
                mpd.command(output.command+" "+QString::number(slider->value()));
                if(!mpd.error.isEmpty()) statusLabel->setText(mpd.error);
            };
            connect(slider,&QSlider::valueChanged,value,[value,slider,commitTimer](int level){
                value->setText(QString::number(level)+"%");
                if(!slider->isSliderDown()) commitTimer->start(160);
            });
            connect(commitTimer,&QTimer::timeout,&menu,commit);
            connect(slider,&QSlider::sliderReleased,&menu,[commitTimer,commit]{commitTimer->stop();commit();});
        }
        auto *scroll=new QScrollArea;
        scroll->setWidget(body);scroll->setWidgetResizable(true);
        scroll->setMinimumWidth(275);scroll->setFixedHeight(qBound(55,body->sizeHint().height()+4,330));
        action->setDefaultWidget(scroll);
        menu.addAction(action);
        menu.exec(outputsButton->mapToGlobal(QPoint(0,0)));
        refreshMPD();
    }

    void refreshMode() {
        outputsButton->setVisible(mode=="mpd");
        modeLabel->setText(mode=="local"?"Local Files · "+QFileInfo(musicFolder).fileName():"MPD · "+mpd.host);
        if(mode=="mpd") refreshMPD(); else {updateNow();fillLocalQueueIfNeeded();}
        updateStreamButton();
        browse("");
    }
    void renderQueue() {
        queueTable->setRowCount(queue.size()); queueTable->setUpdatesEnabled(false);
        for(int i=0;i<queue.size();++i) {
            const auto &t=queue[i]; QStringList cols={QString::number(i+1),t.title,t.artist,timeText(qint64(t.seconds)*1000)};
            for(int c=0;c<4;++c) { auto *item=new QTableWidgetItem(cols[c]); if(i==currentIndex) item->setForeground(QColor("#b8f36b"));
                queueTable->setItem(i,c,item); }
        }
        queueTable->setUpdatesEnabled(true); queueCount->setText(QString("Queue · %1 tracks").arg(queue.size()));
        if(mode=="local") {localQueue=queue; localIndex=currentIndex; saveLocal();}
    }
    void updateNow() {
        Track t=current(); titleLabel->setText(t.title.isEmpty()?"No track selected":t.title);
        subtitleLabel->setText((t.artist+"  ·  "+t.album).trimmed());
        composerLabel->setText(t.composer.isEmpty()?"":"Composed by "+t.composer);
        pathLabel->setText(showPath?t.path:"");
        playButton->setText(playbackState()=="Playing"?"❚❚":"▶");
        if(trayPlay) trayPlay->setText(playbackState()=="Playing"?"Pause":"Play");
        autoButton->setText(QString("%1 · keep %2 tracks").arg(autoFill?"On":"Off").arg(fillTarget));
        if(tray) tray->setToolTip(t.title.isEmpty()?"MMM-UI Linux":t.title+" — "+t.artist);
        renderQueue();
    }
    void playWholeAlbum(int row) {
        if(row<0 || row>=queue.size()) return;
        Track selected=queue[row];
        QVector<Track> tracks;
        if(mode=="local") {
            selected=taggedTrack(selected.path);
            const auto directory=QFileInfo(selected.path).absolutePath();
            const auto files=QDir(directory).entryInfoList(QDir::Files,QDir::Name);
            const QSet<QString> extensions={"mp3","flac","m4a","aac","ogg","opus","wav","aiff","wma"};
            for(const auto &file:files)
                if(extensions.contains(file.suffix().toLower())) tracks.append(taggedTrack(file.absoluteFilePath()));
            if(!selected.album.isEmpty()) {
                for(const auto &track:library)
                    if(QFileInfo(track.path).absolutePath()!=directory && albumMatches(selected,track)) tracks.append(track);
                tracks.erase(std::remove_if(tracks.begin(),tracks.end(),[&](const Track &t){return !albumMatches(selected,t);}),tracks.end());
            }
            orderAlbum(tracks);
            if(tracks.isEmpty()) {statusLabel->setText("No album tracks found");return;}
            queue.removeAt(row);
            for(const auto &track:tracks) queue.insert(row++,track);
            playRow(row-tracks.size());
            return;
        }
        QString request=selected.album.trimmed().isEmpty()
            ? "lsinfo "+MPD::quoted(QFileInfo(selected.path).path()=="."?"":QFileInfo(selected.path).path())
            : "find album "+MPD::quoted(selected.album);
        tracks=MPD::tracks(mpd.command(request));
        if(!mpd.error.isEmpty()) {statusLabel->setText(mpd.error);return;}
        if(!selected.album.trimmed().isEmpty())
            tracks.erase(std::remove_if(tracks.begin(),tracks.end(),[&](const Track &t){return !albumMatches(selected,t);}),tracks.end());
        orderAlbum(tracks);
        if(tracks.isEmpty()) {statusLabel->setText("No album tracks found");return;}
        auto fresh=MPD::tracks(mpd.command("playlistinfo"));
        if(!mpd.error.isEmpty()) {statusLabel->setText(mpd.error);return;}
        auto target=std::find_if(fresh.begin(),fresh.end(),[&](const Track &t){return t.id==selected.id && t.path==selected.path;});
        if(target==fresh.end()) return;
        int position=std::distance(fresh.begin(),target)+1;
        QStringList inserted;
        QString error;
        for(const auto &track:tracks) {
            auto values=MPD::fields(mpd.command("addid "+MPD::quoted(track.path)+" "+QString::number(position++)));
            bool ok=false;
            const auto id=values.value("Id",values.value("id")).toUInt(&ok);
            if(!mpd.error.isEmpty() || !ok) {error=mpd.error.isEmpty()?"No queue ID returned":mpd.error;break;}
            inserted<<QString::number(id);
        }
        bool playing=false;
        if(error.isEmpty()) {
            stopStream();
            mpd.command("playid "+inserted.first());
            error=mpd.error;
            playing=error.isEmpty();
        }
        if(!playing) for(const auto &id:inserted) mpd.command("deleteid "+id);
        else {
            auto remaining=MPD::tracks(mpd.command("playlistinfo"));
            error=mpd.error;
            if(error.isEmpty() && std::any_of(remaining.begin(),remaining.end(),[&](const Track &t){return t.id==selected.id;})) {
                mpd.command("deleteid "+QString::number(selected.id));error=mpd.error;
            }
        }
        refreshMPD();
        statusLabel->setText(error.isEmpty()?QString("Playing album · %1 tracks").arg(tracks.size()):"Whole Album: "+error);
    }
    void playRow(int row) {
        if(row<0 || row>=queue.size()) { if(mode=="local") player->stop(); return; }
        if(mode=="mpd") {stopStream();mpd.command("playid "+QString::number(queue[row].id));refreshMPD();return;}
        currentIndex=row; player->setSource(QUrl::fromLocalFile(queue[row].path)); player->play(); updateNow();
        notifyTrackChange();
    }
    void notifyTrackChange() {
        if(showTrackNotification && tray && currentIndex>=0 && currentIndex<queue.size()) {
            const auto &t=queue[currentIndex];
            tray->showMessage("Now Playing",t.title+(t.artist.isEmpty()?"":" — "+t.artist),
                              QSystemTrayIcon::Information,trackNotificationDuration*1000);
        }
    }
    void moveRow(int from,int to) {
        if(from<0||to<0||from>=queue.size()||to>=queue.size()) return;
        if(mode=="mpd") {mpd.command(QString("moveid %1 %2").arg(queue[from].id).arg(to));refreshMPD();return;}
        Track t=queue.takeAt(from);queue.insert(to,t);
        if(currentIndex==from) currentIndex=to;
        else if(from<currentIndex&&to>=currentIndex) --currentIndex;
        else if(from>currentIndex&&to<=currentIndex) ++currentIndex;
        updateNow();
    }
    void clearQueue() {
        if(mode=="mpd") {mpd.command("clear");refreshMPD();return;}
        player->stop();queue.clear();currentIndex=-1;updateNow();
    }
    void addTrack(const Track &t,bool next) {
        if(t.path.isEmpty()) return;
        if(mode=="mpd") {
            int pos=next?qMax(0,currentIndex+1):queue.size();
            mpd.command("addid "+MPD::quoted(t.path)+" "+QString::number(pos));refreshMPD();return;
        }
        int pos=next?qMin(queue.size(),qMax(0,currentIndex+1)):queue.size(); queue.insert(pos,t);
        if(currentIndex>=pos) ++currentIndex;
        updateNow();
    }
    void addFolderToQueue(const QString &folder,bool next=false,bool play=false) {
        if(mode=="mpd") {
            QStringList files;
            for(const auto &line:mpd.command(folder.isEmpty()?"listall":"listall "+MPD::quoted(folder))) {
                if(line.startsWith("file: ")) files<<line.mid(6);
            }
            if(!mpd.error.isEmpty()) {statusLabel->setText(mpd.error);return;}
            if(files.isEmpty()) {statusLabel->setText("No tracks in folder");return;}
            int position=-1;
            if(next || play) {
                auto values=MPD::fields(mpd.command("status"));
                if(!mpd.error.isEmpty()) {statusLabel->setText(mpd.error);return;}
                int current=values.value("song","-1").toInt();
                if(current>=0) position=current+1;
            }
            QString first;
            for(qsizetype offset=0;offset<files.size();offset+=64) {
                QStringList batch{"command_list_ok_begin"};
                for(qsizetype i=offset;i<qMin(offset+64,files.size());++i) {
                    batch<<"addid "+MPD::quoted(files[i])+(position>=0?" "+QString::number(position+i):"");
                }
                batch<<"command_list_end";
                const auto response=mpd.command(batch.join('\n'));
                if(!mpd.error.isEmpty()) {
                    const QString error=mpd.error;
                    refreshMPD();statusLabel->setText("Folder may be partly queued: "+error);return;
                }
                if(offset==0) for(const auto &line:response) {
                    if(line.startsWith("id: ",Qt::CaseInsensitive)) {first=line.mid(4);break;}
                }
            }
            if(play) {
                bool valid=false;
                const auto id=first.toUInt(&valid);
                if(!valid) {refreshMPD();statusLabel->setText("No queue ID returned");return;}
                stopStream();mpd.command("playid "+QString::number(id));
                if(!mpd.error.isEmpty()) {const QString error=mpd.error;refreshMPD();statusLabel->setText(error);return;}
            }
            refreshMPD();statusLabel->setText(QString("Added %1 tracks").arg(files.size()));return;
        }
        QVector<Track> list;
        for(const auto &t:library) if(t.path.startsWith(folder.endsWith('/')?folder:folder+'/')) list.append(t);
        if(list.isEmpty()) {statusLabel->setText("No tracks in folder");return;}
        int pos=next?qMax(0,currentIndex+1):queue.size();
        for(const auto &t:list) queue.insert(pos++,t);
        updateNow();
        statusLabel->setText(QString("Added %1 tracks").arg(list.size()));
    }
    void refreshMPD() {
        if(mode!="mpd") return;
        QString previousPath=current().path;
        auto st=MPD::fields(mpd.command("status"));
        if(st.isEmpty()) {mpdState="stop";stopStream();statusLabel->setText("MPD: "+mpd.error); return;}
        mpdState=st.value("state","stop");
        randomPlay=st.value("random")=="1";repeat=st.value("repeat")=="1";consume=st.value("consume")=="1";
        {QSignalBlocker a(randomCheck),b(repeatCheck),c(consumeCheck);
         randomCheck->setChecked(randomPlay);repeatCheck->setChecked(repeat);consumeCheck->setChecked(consume);}
        queue=MPD::tracks(mpd.command("playlistinfo"));
        int songId=st.value("songid","-1").toInt(); currentIndex=-1;
        for(int i=0;i<queue.size();++i) if(queue[i].id==songId) currentIndex=i;
        auto elapsed=st.value("elapsed").toDouble();
        int dur=st.value("duration").toDouble();
        progress->setMaximum(qMax(1,dur)); if(!progress->isSliderDown()) progress->setValue(int(elapsed));
        timeLabel->setText(timeText(qint64(elapsed*1000))+" / "+timeText(qint64(dur)*1000));
        int vol=st.value("volume","-1").toInt(); if(vol>=0) {QSignalBlocker block(volume);volume->setValue(vol);}
        statusLabel->setText(QString("MPD connected · %1 tracks").arg(queue.size()));
        updateNow(); maybeFill();
        probeStream();
        syncStream();
        if(!previousPath.isEmpty() && current().path!=previousPath) notifyTrackChange();
    }
    void browse(const QString &path) {
        browserPath=path; browserFolders.clear();browserTracks.clear();
        if(mode=="local") {
            QString root=musicFolder; QString dir=path.isEmpty()?root:path;
            QDir d(dir); for(const auto &info:d.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name)) browserFolders<<info.absoluteFilePath();
            for(const auto &t:library) if(QFileInfo(t.path).absolutePath()==dir) browserTracks.append(t);
            libraryHeader->setText(path.isEmpty()?QFileInfo(root).fileName():QFileInfo(path).fileName());
        } else {
            QStringList response=mpd.command("lsinfo "+MPD::quoted(path));
            for(const auto &line:response) {
                if(line.startsWith("directory: ")) browserFolders<<line.mid(11);
            }
            browserTracks=MPD::tracks(response); libraryHeader->setText(path.isEmpty()?"Library":QFileInfo(path).fileName());
        }
        libraryTable->setRowCount(browserFolders.size()+browserTracks.size());
        for(int i=0;i<browserFolders.size();++i) {
            libraryTable->setItem(i,0,new QTableWidgetItem("📁  "+QFileInfo(browserFolders[i]).fileName()));
            libraryTable->setItem(i,1,new QTableWidgetItem); libraryTable->setItem(i,2,new QTableWidgetItem);
        }
        for(int i=0;i<browserTracks.size();++i) {
            const auto &t=browserTracks[i]; int row=i+browserFolders.size();
            libraryTable->setItem(row,0,new QTableWidgetItem(t.title));
            libraryTable->setItem(row,1,new QTableWidgetItem(t.artist));
            libraryTable->setItem(row,2,new QTableWidgetItem(timeText(qint64(t.seconds)*1000)));
        }
    }
    void search() {
        searchText=searchEdit->text().trimmed(); results.clear(); if(searchText.isEmpty()) return;
        if(mode=="local") {
            for(const auto &t:library) {
                if(t.title.contains(searchText,Qt::CaseInsensitive)||t.artist.contains(searchText,Qt::CaseInsensitive)||
                   t.album.contains(searchText,Qt::CaseInsensitive)||t.composer.contains(searchText,Qt::CaseInsensitive)) results.append(t);
                if(results.size()>=500) break;
            }
        } else results=MPD::tracks(mpd.command("search any "+MPD::quoted(searchText)));
        searchTable->setRowCount(results.size());
        for(int i=0;i<results.size();++i) {
            const auto &t=results[i]; searchTable->setItem(i,0,new QTableWidgetItem(t.title));
            searchTable->setItem(i,1,new QTableWidgetItem(t.artist));
            searchTable->setItem(i,2,new QTableWidgetItem(timeText(qint64(t.seconds)*1000)));
        }
        statusLabel->setText(QString("%1 search results · double click to play next").arg(results.size()));
    }
    void scanLocal(bool force) {
        if(loading) return;
        QString cache=appDir()+"/local-library.json";
        auto old=readJson(cache);
        if(!force && old.value("folder").toString()==musicFolder) {
            for(auto v:old.value("tracks").toArray()) library.append(fromJson(v.toObject()));
            statusLabel->setText(QString("Local library: %1 cached tracks").arg(library.size())); browse(""); return;
        }
        loading=true; statusLabel->setText("Scanning local library…");
        scanWatcher=new QFutureWatcher<QVector<Track>>(this);
        connect(scanWatcher,&QFutureWatcher<QVector<Track>>::finished,this,[this,cache]{
            library=scanWatcher->result();scanWatcher->deleteLater();scanWatcher=nullptr;loading=false;
            QJsonArray a; for(const auto &t:library) a.append(toJson(t));
            writeJson(cache,{{"folder",musicFolder},{"tracks",a}});
            statusLabel->setText(QString("Local library: %1 tracks").arg(library.size()));
            if(mode=="local") {browse("");fillLocalQueueIfNeeded();}
        });
        QString folder=musicFolder;
        scanWatcher->setFuture(QtConcurrent::run([folder]{
            QVector<Track> tracks;
            QDirIterator it(folder,QDir::Files,QDirIterator::Subdirectories);
            QSet<QString> extensions={"mp3","flac","m4a","aac","ogg","opus","wav","aiff","wma"};
            while(it.hasNext()) {QString path=it.next(); if(extensions.contains(QFileInfo(path).suffix().toLower())) tracks.append(taggedTrack(path));}
            return tracks;
        }));
    }
    void fillTo(int target) {
        int needed=qMax(0,target-queue.size()); if(!needed) {statusLabel->setText("Queue already full");return;}
        if(mode=="mpd" && mpdFiles.isEmpty()) {
            for(const auto &line:mpd.command("listall")) if(line.startsWith("file: ")) mpdFiles<<line.mid(6);
        }
        int pool=mode=="local"?library.size():mpdFiles.size();
        if(!pool) {statusLabel->setText("No library tracks available");return;}
        needed=qMin(needed,500); // bound one manual request
        QStringList commands;
        for(int i=0;i<needed;++i) {
            int index=QRandomGenerator::global()->bounded(pool);
            if(mode=="local") queue.append(library[index]);
            else commands<<"add "+MPD::quoted(mpdFiles[index]);
        }
        if(mode=="mpd") {
            mpd.command("command_list_begin\n"+commands.join('\n')+"\ncommand_list_end");
            if(!mpd.error.isEmpty()) {autoFill=false;saveSettings();statusLabel->setText("MPD: "+mpd.error);return;}
            refreshMPD();
        } else updateNow();
        statusLabel->setText(QString("Added %1 random tracks").arg(needed));
    }
    void fillLocalQueueIfNeeded() {
        if(mode=="local" && autoFill && !loading && !library.isEmpty() && queue.size()<fillTarget) {
            fillTo(fillTarget);
        }
    }
    void maybeFill() {
        if(mode=="local") {fillLocalQueueIfNeeded();return;}
        if(autoFill && !loading && queue.size()<fillTarget) {
            const QString endpoint=mpd.host+":"+QString::number(mpd.port);
            QTimer::singleShot(0,this,[this,endpoint]{
                if(mode=="mpd" && autoFill && endpoint==mpd.host+":"+QString::number(mpd.port)) fillTo(fillTarget);
            });
        }
    }
    void showSettings() {
        QDialog d(this); d.setWindowTitle("MMM-UI Settings"); d.resize(520,390);
        auto *form=new QFormLayout(&d);
        auto *source=new QComboBox; source->addItems({"Local Files","MPD Client"}); source->setCurrentIndex(mode=="local"?0:1);
        auto *folder=new QLineEdit(musicFolder); auto *choose=new QPushButton("Choose…");
        auto *folderRow=new QWidget;auto *fr=new QHBoxLayout(folderRow);fr->setContentsMargins(0,0,0,0);fr->addWidget(folder);fr->addWidget(choose);
        connect(choose,&QPushButton::clicked,&d,[&]{QString f=QFileDialog::getExistingDirectory(&d,"Music folder",folder->text());if(!f.isEmpty())folder->setText(f);});
        auto *host=new QComboBox;host->setEditable(true);for(auto v:recent)host->addItem(v.toString());
        host->setEditText(mpd.host+":"+QString::number(mpd.port));
        auto *password=new QLineEdit(mpd.password);password->setEchoMode(QLineEdit::Password);
        auto *streamAddress=new QLineEdit(mpdStreamUrl);
        streamAddress->setPlaceholderText("http://"+mpd.host+":8000/");
        QString editingEndpoint=host->currentText().trimmed();
        auto loadStream=[&](const QString &nextEndpoint) {
            if(nextEndpoint==editingEndpoint) return;
            streamUrls[editingEndpoint]=streamAddress->text().trimmed();
            editingEndpoint=nextEndpoint;
            streamAddress->setText(streamUrls.value(nextEndpoint).toString());
            streamAddress->setPlaceholderText("http://"+nextEndpoint.section(':',0,0)+":8000/");
        };
        connect(host,QOverload<int>::of(&QComboBox::activated),&d,[&](int){loadStream(host->currentText().trimmed());});
        connect(host->lineEdit(),&QLineEdit::editingFinished,&d,[&]{loadStream(host->currentText().trimmed());});
        auto *target=new QSpinBox;target->setRange(1,500);target->setValue(fillTarget);
        auto *autoCheck=new QCheckBox("Keep this many random tracks in the queue");autoCheck->setChecked(autoFill);
        auto *pathCheck=new QCheckBox("Show file path below composer");pathCheck->setChecked(showPath);
        auto *pauseCheck=new QCheckBox("Ask whether to pause MPD when quitting");pauseCheck->setChecked(askPause);
        auto *notificationCheck=new QCheckBox("Show a notification when tracks change");
        notificationCheck->setChecked(showTrackNotification);
        auto *notificationDuration=new QSpinBox;
        notificationDuration->setRange(1,30);
        notificationDuration->setSuffix(" seconds");
        notificationDuration->setValue(trackNotificationDuration);
        notificationDuration->setEnabled(showTrackNotification);
        connect(notificationCheck,&QCheckBox::toggled,notificationDuration,&QWidget::setEnabled);
        auto *rescan=new QPushButton("Rescan local library");
        connect(rescan,&QPushButton::clicked,&d,[&]{musicFolder=folder->text();library.clear();scanLocal(true);});
        form->addRow("Source",source);form->addRow("Music folder",folderRow);
        form->addRow("MPD host:port",host);form->addRow("MPD password",password);
        form->addRow("Stream URL for this server",streamAddress);
        form->addRow(new QLabel("Leave blank to check MPD :8000 and OwnTone :3689/stream.mp3."));
        form->addRow("Fill target",target);form->addRow(autoCheck);form->addRow(pathCheck);
        form->addRow(notificationCheck);form->addRow("Title display duration",notificationDuration);
        form->addRow(pauseCheck);form->addRow(rescan);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        connect(buttons,&QDialogButtonBox::accepted,&d,&QDialog::accept);connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);form->addRow(buttons);
        if(d.exec()!=QDialog::Accepted) return;
        QString previousFolder=musicFolder; musicFolder=folder->text();
        QString h=host->currentText().trimmed();int colon=h.lastIndexOf(':');
        loadStream(h);
        const QString previousEndpoint=mpd.host+":"+QString::number(mpd.port);
        mpd.host=colon>=0?h.left(colon):h;mpd.port=colon>=0?h.mid(colon+1).toInt():6600;
        mpd.password=password->text();
        const QString recentItem=mpd.host+":"+QString::number(mpd.port);
        if(previousEndpoint!=recentItem) mpdFiles.clear();
        rememberServer(recentItem);
        fillTarget=target->value();autoFill=autoCheck->isChecked();showPath=pathCheck->isChecked();
        mpdStreamUrl=streamAddress->text().trimmed();
        streamUrls[mpd.host+":"+QString::number(mpd.port)]=mpdStreamUrl;
        if(mode=="mpd") stopStream();
        showTrackNotification=notificationCheck->isChecked();
        trackNotificationDuration=notificationDuration->value();askPause=pauseCheck->isChecked();
        if(previousFolder!=musicFolder) {library.clear();scanLocal(false);}
        switchMode(source->currentIndex()==0?"local":"mpd");saveSettings();probeStream(true);refreshMode();maybeFill();
    }
    void closeCompletely() {
        if(mode=="mpd"&&askPause&&mpdState=="play") {
            showWindow();
            auto choice=QMessageBox::question(this,"Quit MMM-UI Linux","Pause MPD before quitting?",
                QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel,QMessageBox::No);
            if(choice==QMessageBox::Cancel)return;
            if(choice==QMessageBox::Yes)mpd.command("pause 1");
        }
        saveSettings();saveLocal();tray->hide();QApplication::quit();
    }
protected:
    void closeEvent(QCloseEvent *event) override {event->ignore();closeCompletely();}
};

class MprisRoot : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.mpris.MediaPlayer2")
    Q_PROPERTY(bool CanQuit READ canQuit)
    Q_PROPERTY(bool CanRaise READ canRaise)
    Q_PROPERTY(bool HasTrackList READ hasTrackList)
    Q_PROPERTY(QString Identity READ identity)
public:
    explicit MprisRoot(MainWindow *w):QDBusAbstractAdaptor(w),window(w){}
    bool canQuit() const{return true;} bool canRaise() const{return true;}
    bool hasTrackList() const{return false;} QString identity() const{return "MMM-UI Linux";}
public slots:
    void Raise(){window->showWindow();}
    void Quit(){QMetaObject::invokeMethod(window,"close",Qt::QueuedConnection);}
private: MainWindow *window;
};
class MprisPlayer : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface","org.mpris.MediaPlayer2.Player")
    Q_PROPERTY(QString PlaybackStatus READ playbackStatus)
    Q_PROPERTY(bool CanControl READ canControl)
    Q_PROPERTY(bool CanPlay READ canControl)
    Q_PROPERTY(bool CanPause READ canControl)
    Q_PROPERTY(bool CanGoNext READ canControl)
    Q_PROPERTY(bool CanGoPrevious READ canControl)
public:
    explicit MprisPlayer(MainWindow *w):QDBusAbstractAdaptor(w),window(w){}
    QString playbackStatus() const{return window->playbackState();}
    bool canControl() const{return true;}
public slots:
    void PlayPause(){window->playPause();}
    void Play(){if(window->playbackState()!="Playing")window->playPause();}
    void Pause(){if(window->playbackState()=="Playing")window->playPause();}
    void Next(){window->next();} void Previous(){window->previous();} void Stop(){window->stopPlayback();}
private: MainWindow *window;
};

int main(int argc,char **argv) {
    // Audio playback does not need GPU video codecs. Avoid probing video drivers
    // during Qt Multimedia initialization, which can crash on some Wayland systems.
    qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", ",");
    qputenv("QT_FFMPEG_ENCODING_HW_DEVICE_TYPES", ",");
    QApplication app(argc,argv); app.setApplicationName("MMM-UI-Linux");
    app.setOrganizationName("LordMyschkin");app.setQuitOnLastWindowClosed(false);
    MainWindow window; new MprisRoot(&window);new MprisPlayer(&window);
    auto bus=QDBusConnection::sessionBus();
    bus.registerService("org.mpris.MediaPlayer2.mmm_ui_linux");
    bus.registerObject("/org/mpris/MediaPlayer2",&window,QDBusConnection::ExportAdaptors);
    window.show();return app.exec();
}

#include "main.moc"

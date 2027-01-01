#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QProcess>
#include <QRandomGenerator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>
#include <QXmlStreamReader>

#include <sys/stat.h>
#include <unistd.h>

#include "askpass.h"
#include "backend.h"
#include "diagnosticlog.h"
#include "packagewriter.h"
#include "packmodel.h"
#include "packagereader.h"
#include "pathrewrite.h"
#include "age.h"
#include "restore.h"
#include "restoreflow.h"
#include "restoresteps.h"
#include "pathsafety.h"
#include "scanner.h"
#include "secret.h"
#include "systemfacts.h"
#include "theme.h"
#include "tokens.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Writes a file under root, making its folders.
bool put(const QString &root, const QString &rel, const QByteArray &contents = "x") {
    return QDir(root).mkpath(QFileInfo(rel).path()) && write(root + '/' + rel, contents);
}

const Scanner::Item *find(const QList<Scanner::Item> &items, const QString &id) {
    for (const Scanner::Item &item : items)
        if (item.id == id)
            return &item;
    return nullptr;
}

// A tree as path → what a restore must reproduce: a file's mode, time and
// content, or a link's target as written.
QMap<QString, QString> snapshot(const QString &root) {
    QMap<QString, QString> out;
    QDirIterator it(root, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString rel = QDir(root).relativeFilePath(path);
        struct stat st {};
        if (::lstat(QFile::encodeName(path).constData(), &st) != 0) {
            out[rel] = "missing";
        } else if (S_ISLNK(st.st_mode)) {
            char target[4096];
            const ssize_t n = ::readlink(QFile::encodeName(path).constData(), target, sizeof target);
            out[rel] = "link:" + QFile::decodeName(QByteArray(target, qsizetype(qMax<ssize_t>(n, 0))));
        } else if (S_ISREG(st.st_mode)) {
            QFile file(path);
            const QByteArray hash = file.open(QIODevice::ReadOnly)
                ? QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex() : QByteArray("unreadable");
            out[rel] = QString("file:%1:%2:%3").arg(st.st_mode & 07777, 0, 8).arg(st.st_mtim.tv_sec).arg(QString::fromLatin1(hash));
        }
    }
    return out;
}

// A home with odd names, an empty file, a link, a script, many small files and
// one file bigger than the test's parts.
QList<Scanner::Item> makePackHome(const QString &home) {
    put(home, "Docs/letter.txt", "dear");
    put(home, "Docs/odd names/tab\tand ünïcode ✓.txt", "odd");
    put(home, "Docs/empty", "");
    put(home, "Docs/run.sh", "#!/bin/sh\n");
    QFile::setPermissions(home + "/Docs/run.sh", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner
                          | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther);
    QByteArray big(700 * 1024, Qt::Uninitialized);
    QRandomGenerator(7).fillRange(reinterpret_cast<quint32 *>(big.data()), big.size() / 4);
    put(home, "Docs/big video.mp4", big);
    for (int i = 0; i < 40; ++i)
        put(home, QString("Docs/notes/n%1.md").arg(i), QByteArray(5000, char('a' + i % 26)));
    QFile::link("letter.txt", home + "/Docs/link to letter");
    put(home, ".config/app/settings.conf", "x=1\n");

    Scanner::Item docs;
    docs.id = "personal:Docs";
    docs.group = "personal";
    docs.travel = "copy";
    docs.tree = "Docs";
    Scanner::Item settings;
    settings.id = "apps.app";
    settings.group = "apps";
    settings.travel = "copy";
    settings.paths = {".config/app/settings.conf"};
    return {docs, settings};
}

PackageWriter::Options packOptions(const QString &home, const QString &folder) {
    PackageWriter::Options options;
    options.home = home;
    options.folder = folder;
    options.name = "test-2026-12-12";
    options.partSize = 256 * 1024;
    options.header = {{"hostname", "test"}};
    options.report = {{"packages.txt", "steam\n"}};
    return options;
}

// Every folder below root, which snapshot() leaves out.
QStringList folders(const QString &root) {
    QStringList out;
    QDirIterator it(root, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext())
        out << QDir(root).relativeFilePath(it.next());
    out.sort();
    return out;
}

// An old home under one name, packed: personal files, settings that name the
// home, an agent folder named after it, links, and a file bigger than a part.
QString packOldHome(const QString &dir, QStringList *ids) {
    const QString old = dir + "/home/alex", out = dir + "/package";
    QList<Scanner::Item> items = makePackHome(old);
    put(old, "Docs/where.txt", (old + "/Docs is where I keep things\n").toUtf8());
    put(old, ".config/app/settings.conf", ("path=" + old + "/.local/bin\nother=" + old + "2/x\n").toUtf8());
    put(old, ".config/app/keep.conf", "mine\n");
    put(old, ".config/app/icon.bin", QByteArray("\0\1", 2) + old.toUtf8());
    QFile::link("settings.conf", old + "/.config/app/current");
    QFile::link("/etc/hostname", old + "/Docs/outside");
    QString dashed = old;
    dashed.replace('/', '-');
    put(old, ".claude/projects/" + dashed + "-Projects-site/s.jsonl", ("{\"cwd\":\"" + old + "/Projects/site\"}\n").toUtf8());
    ::chmod(qPrintable(old + "/.claude/projects/" + dashed + "-Projects-site"), 0700);
    items[1].paths << ".config/app/keep.conf" << ".config/app/icon.bin" << ".config/app/current";
    Scanner::Item agent;
    agent.id = "agents.claude";
    agent.group = "agents";
    agent.travel = "copy";
    agent.tree = ".claude";
    items << agent;
    PackageWriter::Options options = packOptions(old, out);
    options.header.insert("home", old);
    if (PackageWriter::pack(items, options).status != PackageWriter::Result::Done)
        return {};
    *ids = {"personal:Docs", "apps.app", "agents.claude"};
    return out + "/test-2026-12-12.omamove";
}

// A fresh home under another name: Omarchy's own copy of one setting, and a
// file of the user's that the package also has.
QString freshHome(const QString &dir, Restore::Options *options) {
    const QString home = dir + "/home/anna";
    put(home, ".config/app/settings.conf", "omarchy default\n");
    put(home, ".config/app/keep.conf", "already here\n");
    put(dir, "omarchy/config/app/settings.conf", "omarchy default\n");
    QDir().mkpath(home + "/Work/tries");
    options->home = home;
    options->journal = dir + "/journal";
    options->omarchyConfig = dir + "/omarchy/config";
    options->skel = dir + "/skel";
    return home;
}

// Stand-ins for Omarchy's commands, pacman, hyprctl and the floating
// terminal: each logs its arguments to fake/log, keeps its state in fake/, and
// fails when its name is in fake/fail. They write only into fake/ and the test home.
QString fakeCommands(const QString &dir, const QString &home) {
    const QString bin = dir + "/bin", fake = dir + "/fake";
    QDir().mkpath(bin);
    QDir().mkpath(fake);
    const QMap<QString, QString> scripts{
        {"omarchy-launch-floating-terminal-with-presentation", "bash -c \"$*\""},
        {"omarchy-version", "cat \"$F/version\""},
        {"omarchy-snapshot", "fails && { echo 'No Snapper configs found'; exit \"$(cat \"$F/snapshot-code\" 2>/dev/null || echo 1)\"; }; echo 'Snapshot 1 created'"},
        {"pacman", "case $1 in -Qq) cat \"$F/installed\";; -Slq) cat \"$F/available\";; -Qqe) cat \"$F/explicit\" 2>/dev/null;; -Ql) cat \"$F/files\";; "
                   // Names the ones no installed package is or provides, and then exits 127.
                   "-T) shift 2; code=0; for p; do grep -qx \"$p\" \"$F/installed\" \"$F/provided\" 2>/dev/null || { echo \"$p\"; code=127; }; done; exit $code;; esac"},
        // The AUR: aur holds what it has by name, aur-provides-<name> what says it replaces that one.
        {"curl", "fails && exit 6; for url; do :; done; case $url in "
                 "*/info*) cat \"$F/aur\";; */search/*) name=${url##*/}; cat \"$F/aur-provides-${name%%\\?*}\" 2>/dev/null || echo '{\"results\":[]}';; esac"},
        // All or none, as pacman: a name in fake/refuse stops the whole install.
        {"omarchy-pkg-add", "fails && exit 1; for p; do grep -qx \"$p\" \"$F/refuse\" 2>/dev/null && exit 1; done; printf '%s\\n' \"$@\" >> \"$F/installed\""},
        {"omarchy-pkg-aur-add", "fails && exit 1; printf '%s\\n' \"$@\" >> \"$F/installed\""},
        {"flatpak", "case $1 in list) cat \"$F/flatpaks\" 2>/dev/null;; install) shift 4; printf '%s\\n' \"$@\" >> \"$F/flatpaks\";; esac"},
        {"omarchy-webapp-install", "fails && exit 1; mkdir -p \"$H/.local/share/applications\"; touch \"$H/.local/share/applications/$1.desktop\""},
        {"omarchy-plugin-add", "fails && exit 1; mkdir -p \"$H/.config/omarchy/plugins/$(basename \"$1\" .git)\""},
        {"omarchy-theme-install", "fails && exit 1; mkdir -p \"$H/.config/omarchy/themes/$(basename \"$1\" .git)\""},
        {"omarchy-theme-set", "true"},
        // Placing a widget after one this bar doesn't have fails.
        {"omarchy-plugin-enable", "fails && exit 1; [ \"$4\" = --after ] && [ \"$5\" = gone ] && exit 1; true"},
        {"omarchy-icons-set", "[ \"$1\" = arcade ]"},
        {"hyprctl", "[ \"$1\" = reload ] && [ -f \"$F/errors-after\" ] && cp \"$F/errors-after\" \"$F/errors\"; true"},
        // Checks the config as Hyprland does: its log first, then the result.
        {"Hyprland", "printf 'DEBUG ]: log\\n\\n======== Config parsing result:\\n\\n'; cat \"$F/errors\" 2>/dev/null || echo 'config ok'"},
        {"omarchy-shell", "true"},
        {"omarchy-system", "true"},  // a test must never reach the real logout
        {"omarchy-show-done", "true"},
        {"systemctl", "fails && exit 1; true"},
        // Checks the password on stdin (-S -v), or runs a command, noting that the app's helper was there to ask.
        {"sudo", "if [ \"$*\" = '-k -S -p  -v' ]; then read -r p; [ \"$p\" = \"$(cat \"$F/password\" 2>/dev/null || echo secret)\" ]; exit; fi; "
                 "[ -n \"$SUDO_ASKPASS\" ] && [ -n \"$OMAMOVE_ASKPASS_SOCKET\" ] && echo \"sudo askpass $*\" >> \"$F/log\"; exec \"$@\""},
    };
    for (auto it = scripts.begin(); it != scripts.end(); ++it) {
        const QString path = bin + '/' + it.key();
        write(path, QString("#!/bin/bash\nF=%1\nH=%2\necho \"%3 $*\" >> \"$F/log\"\n"
                            "fails() { grep -qx '%3' \"$F/fail\" 2>/dev/null; }\n"
                            // A command named in slow hangs, for "Skip the rest of this step".
                            "grep -qx '%3' \"$F/slow\" 2>/dev/null && sleep 60\n%4\n")
                        .arg(fake, home, it.key(), it.value()).toUtf8());
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    write(fake + "/version", "4.6.1-1\n");
    write(fake + "/aur", R"({"type":"multiinfo","results":[{"Name":"yay-thing","Version":"2.0-1","NumVotes":3,"OutOfDate":null}]})");
    write(fake + "/installed", "base\ngit\n");
    write(fake + "/available", "base\ngit\nsteam\n");
    qputenv("PATH", (bin + ':' + qEnvironmentVariable("PATH")).toUtf8());
    return fake;
}

// A package with every kind of step in it: personal files, settings, a theme
// made by hand, a web app's icon, and lists to reinstall.
QString packForSteps(const QString &dir, QStringList *items, const QString &password = {}) {
    const QString old = dir + "/home/alex";
    QList<Scanner::Item> packed = makePackHome(old);
    QFile::link("/etc/hostname", old + "/Docs/outside");
    put(old, ".config/omarchy/themes/mine/colors.toml", "accent = \"#ffffff\"\n");
    put(old, ".local/share/icons/hicolor/256x256/apps/HEY.png", "png");
    Scanner::Item mine;
    mine.id = "handmade.themes.mine";
    mine.group = "reinstall";
    mine.travel = "copy";
    mine.tree = ".config/omarchy/themes/mine";
    put(old, ".config/omarchy/plugins/pet/Main.qml", "Item {}\n");
    Scanner::Item pet;
    pet.id = "handmade.plugins.pet";
    pet.group = "reinstall";
    pet.label = "pet";
    pet.travel = "copy";
    pet.tree = ".config/omarchy/plugins/pet";
    packed << pet;
    Scanner::Item icons;
    icons.id = "reinstall.webapps";
    icons.group = "reinstall";
    icons.travel = "copy";
    icons.paths = {".local/share/icons/hicolor/256x256/apps/HEY.png"};
    put(old, ".config/hypr/monitors.lua", "monitor = 'DP-1'\n");
    put(old, ".config/app/paths.conf", (old + "/Docs\n").toUtf8());
    packed[1].paths << ".config/app/paths.conf";
    Scanner::Item monitors;
    monitors.id = "omarchy.monitors";
    monitors.group = "omarchy";
    monitors.app = "Hyprland";
    monitors.label = "Monitors";
    monitors.travel = "copy";
    monitors.hardware = true;
    monitors.paths = {".config/hypr/monitors.lua"};
    monitors.needs = {"omarchy.state"};  // stands in for a file hyprland.lua loads
    put(old, ".config/omarchy/plugins/clock/Main.qml", "Text {}\n");
    Scanner::Item clock;
    clock.id = "changes.plugins.clock";
    clock.group = "reinstall";
    clock.travel = "copy";
    clock.paths = {".config/omarchy/plugins/clock/Main.qml"};
    packed << mine << icons << monitors << clock;
    PackageWriter::Options options = packOptions(old, dir + "/package");
    options.header = {{"home", old}, {"omarchyVersion", "4.6.1"}, {"theme", "mine"}, {"iconSet", "arcade"}};
    options.password = password;
    put(old, ".local/state/omarchy/settings/font", "JetBrainsMono\n");
    Scanner::Item state;
    state.id = "omarchy.state";
    state.group = "omarchy";
    state.travel = "copy";
    state.tree = ".local/state/omarchy/settings";
    packed << state;
    if (!password.isEmpty()) {
        put(old, ".ssh/id_ed25519", "secret\n");
        Scanner::Item ssh;
        ssh.id = "secrets.ssh";
        ssh.group = "secrets";
        ssh.travel = "copy";
        ssh.tree = ".ssh";
        // A login keyring, a browser login (a secret outside the Secrets group) and default apps.
        // A keyring with a password of its own, by its file header.
        put(old, ".local/share/keyrings/Default_keyring.keyring", QByteArray("GnomeKeyring\n\r\0\nold keyring\n", 28));
        Scanner::Item keyring;
        keyring.id = "secret.keyring";
        keyring.group = "secrets";
        keyring.travel = "secret";
        keyring.paths = {".local/share/keyrings/Default_keyring.keyring"};
        put(old, ".config/chromium/Default/Login Data", "logins\n");
        Scanner::Item logins;
        logins.id = "browsers.chromium-family.secrets";
        logins.group = "browsers";
        logins.travel = "secret";
        logins.paths = {".config/chromium/Default/Login Data"};
        put(old, ".config/mimeapps.list", "[Default Applications]\ntext/html=brave.desktop\n");
        packed[1].paths << ".config/mimeapps.list";
        packed << ssh << keyring << logins;
    }
    options.report = {
        {"packages.txt", "steam\nghost\ngit\nhtop\nlinux-firmware\n"},
        {"apps.json", R"([{"package":"steam","name":"Steam","description":"A store and launcher for games","system":false},{"package":"ghost","system":false},)"
                      R"({"package":"git","system":false},{"package":"htop","system":false},{"package":"linux-firmware","system":true},{"package":"yay-thing","version":"2.0-1","url":"https://example.com/yay","system":false}])"},
        {"aur.txt", "yay-thing\n"},
        {"flatpak.txt", "org.example.App\n"},
        {"webapps.json", R"([{"name":"HEY","url":"https://hey.com","icon":"HEY","iconFile":".local/share/icons/hicolor/256x256/apps/HEY.png"}])"},
        {"plugins.json", R"([{"name":"weather","kind":"git","url":"https://example.com/weather.git"},{"name":"clock","kind":"git","url":"https://example.com/clock.git"}])"},
        {"themes.json", R"([{"name":"tokyo","kind":"git","url":"https://example.com/tokyo.git"},{"name":"linked","kind":"link","target":"/srv/themes/linked"}])"},
        {"bar.json", R"([{"folder":"weather","id":"acme.weather","section":"right","after":"omarchy.tray"},{"folder":"clock","id":"acme.clock","section":"left"},)"
                     R"({"folder":"pet","id":"acme.pet","section":"left","after":"gone"},{"folder":"weather","id":"bad id; rm","section":"right"}])"},
    };
    if (PackageWriter::pack(packed, options).status != PackageWriter::Result::Done)
        return {};
    *items = {"personal:Docs", "apps.app", "omarchy.state", "handmade.themes.mine", "reinstall.webapps", "reinstall.repo", "reinstall.aur",
              "reinstall.flatpak", "reinstall.plugins", "plugin:weather", "reinstall.themes",
              "app:steam", "app:ghost", "app:git", "app:yay-thing", "app:org.example.App", "webapp:HEY", "theme:tokyo"};
    return dir + "/package/test-2026-12-12.omamove";
}

// With OMAMOVE_SHOTS set to a folder, the window tests save a picture of each screen there, to look at.
void shot(QQuickWindow *window, const QString &name) {
    const QString folder = qEnvironmentVariable("OMAMOVE_SHOTS");
    if (!folder.isEmpty()) {
        QTest::qWait(300);
        window->grabWindow().save(folder + '/' + name + ".png");
    }
}

// Runs the current step to its end, giving the fake sudo's password first when the step needs it.
bool runStep(RestoreSteps &steps) {
    if (steps.needsPassword()) {
        bool given = false, ok = false;
        steps.givePassword("secret", [&](bool took) { given = true; ok = took; });
        if (!QTest::qWaitFor([&] { return given; }, 10000) || !ok)
            return false;
    }
    QSignalSpy finished(&steps, &RestoreSteps::stepFinished);
    steps.run();
    return finished.wait(30000);
}

// Runs the README's own commands, as someone recovering by hand would.
bool recoverByHand(const QString &folder, const QString &name) {
    QStringList commands;
    for (const QString &line : PackageWriter::readme(name).split('\n'))
        if (line.startsWith("    ") && !line.contains("manifest.json"))
            commands << line.mid(4);
    QProcess bash;
    bash.setWorkingDirectory(folder);
    bash.setProcessChannelMode(QProcess::ForwardedChannels);
    bash.start("bash", {"-euo", "pipefail", "-c", commands.join('\n')});
    return bash.waitForFinished(60000) && bash.exitStatus() == QProcess::NormalExit && bash.exitCode() == 0;
}

QByteArray shell(const QString &folder, const QString &command) {
    QProcess bash;
    bash.setWorkingDirectory(folder);
    bash.start("bash", {"-euo", "pipefail", "-c", command});
    bash.waitForFinished(60000);
    return bash.readAllStandardOutput();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                // QT_TR_NOOP marks text kept in English and translated where it is shown.
                if ((word != "qsTr" && word != "tr" && word != "QT_TR_NOOP") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class OmamoveTests : public QObject {
    Q_OBJECT

private slots:
    void askpassHandsThePasswordToItsHelper() {
        Askpass::Server server;
        QVERIFY(server.hold("s3cret"));
        // In the user's own runtime folder, opened to the user only.
        QVERIFY(server.socket().startsWith(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/omamove-askpass-"));
        QVERIFY(!(QFile::permissions(server.socket()) & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));
        // The helper blocks on the socket, so it asks from a thread while this one serves.
        QByteArray got;
        QThread *helper = QThread::create([&] { got = Askpass::fetch(server.socket()); });
        helper->start();
        QTRY_VERIFY(helper->isFinished());
        delete helper;
        QCOMPARE(got, QByteArray("s3cret\n"));

        // As sudo runs it: a separate process, through a link to this very program, gets it.
        QTemporaryDir dir;
        const auto ask = [&](const QString &helper) {
            QProcess process;
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(Askpass::socketVariable, server.socket());
            process.setProcessEnvironment(env);
            process.start(helper, {"[sudo] password: "});
            // Waits with the event loop running, so this thread's server can answer.
            if (!QTest::qWaitFor([&] { return process.state() == QProcess::NotRunning; }, 15000))
                return QByteArray("timed out");
            return process.exitCode() == 0 ? process.readAllStandardOutput() : QByteArray();
        };
        QVERIFY(QFile::link(QCoreApplication::applicationFilePath(), dir.filePath(Askpass::helperName)));
        QCOMPARE(ask(dir.filePath(Askpass::helperName)), QByteArray("s3cret\n"));
        // Any other program is turned away, even a copy of this one.
        QDir().mkpath(dir.filePath("copy"));
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), dir.filePath(QString("copy/") + Askpass::helperName)));
        QCOMPARE(ask(dir.filePath(QString("copy/") + Askpass::helperName)), QByteArray());
        // Forgotten, there is nothing left to ask.
        const QString socket = server.socket();
        server.forget();
        QVERIFY(!server.holding());
        QVERIFY(Askpass::fetch(socket).isEmpty());
    }

    void initTestCase() { QQuickStyle::setStyle("Material"); }

    // Kernels, firmware, drivers, fonts and libraries are held back; commands, bundles and plugins are offered.
    void systemPackagesAreHeldBack() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        fakeCommands(dir.path(), dir.filePath("home"));
        write(dir.filePath("fake/files"),
              "git /usr/bin/git\n"
              "linux /usr/lib/modules/6.1/vmlinuz\n"
              "linux-firmware /usr/share/licenses/linux-firmware/LICENSE\n"
              "noto-fonts /usr/share/fonts/noto/NotoSans.ttf\nnoto-fonts /usr/share/fontconfig/conf.avail/66-noto.conf\n"
              "libyaml /usr/lib/libyaml.so.0\nlibyaml /usr/include/yaml.h\nlibyaml /usr/share/licenses/libyaml/License\n"
              "python-gobject /usr/lib/python3.14/site-packages/gi/__init__.py\n"
              "qemu-desktop /usr/share/licenses/qemu-desktop/LICENSE\n"
              "php-sqlite /usr/lib/php/modules/sqlite3.so\n"
              "tesseract-data-eng /usr/share/tessdata/eng.traineddata\n");
        QSet<QString> system;
        SystemFacts::launcherNames({"git", "linux", "linux-firmware", "noto-fonts", "libyaml", "python-gobject", "qemu-desktop", "php-sqlite",
                       "tesseract-data-eng", "base"}, &system);
        QCOMPARE(system, QSet<QString>({"linux", "linux-firmware", "noto-fonts", "libyaml", "python-gobject"}));
        qputenv("PATH", path);
    }

    void packModelGroupsTicksAndLocks() {
        QTemporaryDir dir;
        const QString home = dir.path();
        put(home, ".config/omarchy/themes/mine/colors.toml", "accent = \"#ffffff\"");
        const auto make = [](const QString &id, const QString &group, const QString &app, const QString &label) {
            Scanner::Item item;
            item.id = id;
            item.group = group;
            item.app = app;
            item.label = label;
            item.travel = QStringLiteral("copy");
            item.size = 10;
            item.files = 1;
            item.paths = {id};
            return item;
        };
        QList<Scanner::Item> items{make("personal:Docs", "personal", "", "Docs"),
                                   make("omarchy.input", "omarchy", "Hyprland", "Input"),
                                   make("omarchy.monitors", "omarchy", "Hyprland", "Monitors"),
                                   make("omarchy.bar", "omarchy", "Waybar", "Bar"),
                                   make("secret.ssh", "secrets", "SSH", "Keys"),
                                   make("other:thing", "other", "", "thing")};
        items[2].hardware = true;
        items[4].travel = QStringLiteral("secret");
        SystemFacts::Lists lists;
        lists.repo = {"git", "vim"};
        lists.names = {{"vim", "Vim"}};
        lists.system = {"git"};
        lists.themes = {{"mine", "hand-made", "", ""}, {"tokyo", "git", "https://example.com/tokyo", ""}};
        lists.packages = SystemFacts::packageInfo("Name            : vim\nVersion         : 9.1\nDescription     : Vi Improved: a text editor\nURL             : https://www.vim.org\n\n"
                                                       "Name            : git\nDescription     : None\n");
        // Two plugins: one on the bar after the tray, one in the folder but not switched on.
        lists.plugins = {{"weather", "git", "https://example.com/weather.git", ""}, {"off", "git", "https://example.com/off.git", ""}};
        put(home, ".config/omarchy/plugins/weather/manifest.json", R"({"id":"acme.weather","description":"The weather, in the bar"})");
        put(home, ".config/omarchy/plugins/off/manifest.json", R"({"id":"acme.off"})");
        put(home, ".config/omarchy/shell.json", R"({"bar":{"layout":{"right":[{"id":"omarchy.tray"},{"id":"acme.weather"}]}}})");

        PackModel model;
        model.setContents(items, Scanner::loadCatalogue(), lists, "notes", home);
        const auto rowOf = [&](const QString &label) {
            for (int row = 0; row < model.rowCount(); ++row)
                if (model.data(model.index(row), PackModel::LabelRole).toString() == label)
                    return row;
            return -1;
        };
        const auto get = [&](const QString &label, int role) { return model.data(model.index(rowOf(label)), role); };

        // Groups in the catalogue's order, only the first open; an app with two
        // items gets a row of its own, a lone item is named after its app.
        QCOMPARE(model.data(model.index(0), PackModel::LabelRole).toString(), QString("Personal files"));
        QVERIFY(get("Personal files", PackModel::ExpandedRole).toBool());
        QVERIFY(!get("Omarchy & Hyprland", PackModel::ExpandedRole).toBool());
        QVERIFY(!get("Input", PackModel::ShownRole).toBool());
        QCOMPARE(get("Hyprland", PackModel::KindRole).toString(), QString("app"));
        QCOMPARE(get("Input", PackModel::DepthRole).toInt(), 2);
        QCOMPARE(get("Waybar", PackModel::DepthRole).toInt(), 1);
        QCOMPARE(get("Waybar", PackModel::DetailRole).toString(), QString("Bar"));
        QCOMPARE(get("Packages", PackModel::DetailRole).toString(), QString("2 to reinstall"));
        QCOMPARE(get("mine", PackModel::DetailRole).toString(), QString("Theme made by hand"));

        // Hardware-specific, Other and secrets start unticked; a closed group
        // counts its items' tags.
        QCOMPARE(get("Hyprland", PackModel::CheckRole).toInt(), 1);
        QCOMPARE(get("Other", PackModel::CheckRole).toInt(), 0);
        QVERIFY(get("SSH", PackModel::LockedRole).toBool());
        const QVariantList tags = get("Omarchy & Hyprland", PackModel::TagsRole).toList();
        QVERIFY(tags.contains(QVariantMap{{"kind", "hardware"}, {"count", 1}}));

        // Ticking a locked secret turns encryption on; turning it off unticks it.
        model.toggle(rowOf("SSH"));
        QVERIFY(model.encrypted());
        QCOMPARE(get("SSH", PackModel::CheckRole).toInt(), 2);
        model.setEncrypted(false);
        QCOMPARE(get("SSH", PackModel::CheckRole).toInt(), 0);

        // A partly ticked group ticks everything, then nothing.
        const int group = rowOf("Omarchy & Hyprland");
        model.toggle(group);
        QCOMPARE(get("Monitors", PackModel::CheckRole).toInt(), 2);
        model.toggle(group);
        QCOMPARE(get("Input", PackModel::CheckRole).toInt(), 0);
        model.toggle(group);


        // Keyboard moves skip what a closed group hides.
        QCOMPARE(model.nextShown(rowOf("Docs"), 1), group);
        QCOMPARE(model.nextShown(group, -1), rowOf("Docs"));

        // The lists travel in the report, not as files.
        QMap<QString, QByteArray> report;
        for (const auto &[name, data] : model.report())
            report[name] = data;
        QCOMPARE(report.value("packages.txt"), QByteArray("git\nvim\n"));
        QVERIFY(report.value("themes.json").contains("tokyo"));
        QVERIFY(!report.value("themes.json").contains("\"mine\""));
        // Not choices: the notes and the apps' launcher names travel whatever is ticked, and aren't rows.
        QCOMPARE(report.value("not-copied.txt"), QByteArray("notes"));
        const QJsonArray apps = QJsonDocument::fromJson(report.value("apps.json")).array();
        QCOMPARE(apps.size(), 2);  // every package, so the restore knows which give a command
        QCOMPARE(apps.at(0).toObject().value("system").toBool(), true);
        QCOMPARE(apps.at(1).toObject().value("name").toString(), QString("Vim"));
        QCOMPARE(apps.at(1).toObject().value("description").toString(), QString("Vi Improved: a text editor"));
        QVERIFY(!apps.at(0).toObject().contains("description"));
        QCOMPARE(apps.at(1).toObject().value("version").toString(), QString("9.1"));
        QCOMPARE(apps.at(1).toObject().value("url").toString(), QString("https://www.vim.org"));
        // Where each plugin was on, and what it says it does, for the restore.
        QCOMPARE(QJsonDocument::fromJson(report.value("bar.json")).array(),
                 QJsonArray({QJsonObject{{"folder", "weather"}, {"id", "acme.weather"}, {"section", "right"}, {"after", "omarchy.tray"}}}));
        QCOMPARE(QJsonDocument::fromJson(report.value("plugins.json")).array().at(0).toObject().value("description").toString(),
                 QString("The weather, in the bar"));
        for (int row = 0; row < model.rowCount(); ++row)
            QVERIFY(model.data(model.index(row), PackModel::LabelRole).toString() != "Noted, not copied");
    }

    void backendScansAndPacks() {
        QTemporaryDir dir;
        const QString home = dir.filePath("home"), out = dir.filePath("out");
        put(home, "Documents/letter.txt", "dear");
        put(home, ".ssh/id_ed25519", "secret");
        QDir().mkpath(out);
        Backend backend(nullptr, home, dir.filePath("omarchy"));
        backend.partSize = 64 * 1024;
        backend.scan();
        QTRY_COMPARE_WITH_TIMEOUT(backend.page(), QString("choose"), 30000);

        // The Pack button says what's missing, one thing at a time.
        QCOMPARE(backend.packBlocker(), QString("Choose where to save the package."));
        backend.setDestination(out);
        QCOMPARE(backend.packBlocker(), QString());
        backend.model()->setEncrypted(true);
        QCOMPARE(backend.packBlocker(), QString("Type a password for the package."));
        backend.setProperty("password", "one");
        backend.setProperty("passwordAgain", "two");
        QCOMPARE(backend.packBlocker(), QString("The two passwords don't match."));
        backend.setProperty("passwordAgain", "one");
        QCOMPARE(backend.packBlocker(), QString("Tick “I've saved this password” to go on."));
        backend.setProperty("passwordSaved", true);
        QCOMPARE(backend.packBlocker(), QString());
        backend.model()->setEncrypted(false);

        backend.pack();
        QCOMPARE(backend.page(), QString("packing"));
        QTRY_COMPARE_WITH_TIMEOUT(backend.page(), QString("packed"), 30000);
        QVERIFY2(backend.error().isEmpty(), qPrintable(backend.error()));
        const QString folder = out + '/' + backend.packageName();
        QCOMPARE(backend.packagePath(), folder);
        QVERIFY(QFile::exists(folder + '/' + backend.packageName() + ".omamove"));
        QVERIFY(backend.partsVerified() >= 1);
        QCOMPARE(backend.done(), backend.total());
        // The packing screen's stages: each group with something ticked, and the one written last.
        QVERIFY(!backend.stages().isEmpty());
        QCOMPARE(backend.stages().value(0).toMap().value("label").toString(), QString("Personal files"));
        QVERIFY(!backend.workingGroup().isEmpty());

        // The secret stayed home: it is locked while encryption is off.
        QProcess list;
        list.setWorkingDirectory(folder);
        list.start("sh", {"-c", "for f in *.omamove.0*; do bsdtar -tf \"$f\"; done"});
        QVERIFY(list.waitForFinished());
        const QString members = QString::fromUtf8(list.readAllStandardOutput());
        QVERIFY2(members.contains("Documents/letter.txt"), qPrintable(members));
        QVERIFY(!members.contains("id_ed25519"));

        // Back to the list, and the same name today is refused rather than overwritten.
        backend.backToStart();
        QCOMPARE(backend.page(), QString("choose"));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
        QCOMPARE(theme.textSize(), 12);
    }

    void themeFollowsTheTextSize() {
        // The theme's shell.toml sets a size; the user's own file, written by
        // `omarchy display text size`, wins over it and is followed live.
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/shell.toml", "[bar]\nbase-size = 99\n\n[font]\n# comment\nbase-size = 14\n"));
        const QString user = dir.filePath("config/omarchy/shell.toml");
        Theme theme(dir.path(), nullptr, {}, {}, user);
        QCOMPARE(theme.textSize(), 14);

        QVERIFY(QDir(dir.path()).mkpath("config/omarchy"));
        QVERIFY(write(user, "[font]\nbase-size = 16.4 # bigger\n"));
        QTRY_COMPARE(theme.textSize(), 16);

        QVERIFY(write(user, "[font]\nbase-size = 0\n"));
        QTRY_COMPARE(theme.textSize(), 1);
    }

    void pathSafetyRejectsEscapes() {
        QVERIFY(PathSafety::isSafeRelative(".config/hypr/bindings.lua"));
        QVERIFY(PathSafety::isSafeRelative("Documents/a file (1).txt"));
        for (const QString &bad : {QString(), QString("/etc/passwd"), QString("../outside"), QString("a/../b"),
                                   QString("a//b"), QString("./a"), QString("a\\b"), QString("a") + QChar::Null + "b"})
            QVERIFY2(!PathSafety::isSafeRelative(bad), qPrintable(bad));

        QVERIFY(PathSafety::isBeneath("/home/u/.config", "/home/u"));
        QVERIFY(PathSafety::isBeneath("/home/u", "/home/u/"));
        QVERIFY(!PathSafety::isBeneath("/home/user2/x", "/home/u"));
        QCOMPARE(PathSafety::relativeBelowHome("/home/u/a/b", "/home/u"), QString("a/b"));
        QVERIFY(PathSafety::relativeBelowHome("/home/other/a", "/home/u").isEmpty());
    }

    void pathSafetyRefusesSymlinks() {
        QTemporaryDir home, outside;
        QVERIFY(QDir(home.path()).mkpath("real/inner"));
        QVERIFY(QFile::link(outside.path(), home.filePath("link")));

        QString reason;
        QVERIFY(!PathSafety::hasSymlink(home.path(), "real/inner/file", &reason));
        QVERIFY(PathSafety::hasSymlink(home.path(), "link/file", &reason));
        QVERIFY(reason.contains("link/file"));

        // Parents are created one part at a time, and never through a link.
        QString error;
        QVERIFY(PathSafety::createSafeParents(home.path(), "new/deep/folder", &error));
        QVERIFY(QFileInfo(home.filePath("new/deep/folder")).isDir());
        QVERIFY(!PathSafety::createSafeParents(home.path(), "link/escaped", &error));
        QVERIFY(!QFileInfo::exists(outside.filePath("escaped")));
        QVERIFY(!PathSafety::createSafeParents(home.path(), "../escaped", &error));
    }

    void catalogueIsWellFormed() {
        const QJsonObject catalogue = Scanner::loadCatalogue();
        QSet<QString> groups, ids;
        for (const QJsonValue &group : catalogue.value("groups").toArray())
            groups << group.toObject().value("id").toString();
        const QJsonArray entries = catalogue.value("entries").toArray();
        QVERIFY(entries.size() > 20);
        for (const QJsonValue &value : entries) {
            const QJsonObject entry = value.toObject();
            const QString id = entry.value("id").toString();
            QVERIFY2(!ids.contains(id), qPrintable("duplicate id " + id));
            ids << id;
            QVERIFY2(groups.contains(entry.value("group").toString()), qPrintable(id));
            QVERIFY2(QStringList({"copy", "secret"}).contains(entry.value("travel").toString()), qPrintable(id));
            QVERIFY2(!entry.value("label").toString().isEmpty(), qPrintable(id));
            for (const QJsonValue &glob : entry.value("include").toArray())
                QVERIFY2(!glob.toString().startsWith('*') && !glob.toString().startsWith('/'), qPrintable(id));
        }
        QVERIFY(!catalogue.value("notes").toArray().isEmpty());
    }

    void globsMatchLikeTheCatalogueSays() {
        QVERIFY(Scanner::globRegex(".config/zen/*/places.sqlite*").match(".config/zen/a b/places.sqlite-wal").hasMatch());
        QVERIFY(!Scanner::globRegex(".config/zen/*/places.sqlite*").match(".config/zen/a/b/places.sqlite").hasMatch());
        QVERIFY(Scanner::globRegex(".config/hypr").match(".config/hypr/sub/x.lua").hasMatch());
        QVERIFY(!Scanner::globRegex(".config/hypr").match(".config/hyprland").hasMatch());
        QVERIFY(Scanner::globRegex("**/Cache").match("Cache").hasMatch());
        QVERIFY(Scanner::globRegex("**/Cache").match(".config/x/Default/Cache/data_1").hasMatch());
        QVERIFY(!Scanner::globRegex("**/Cache").match(".config/x/CacheStorage").hasMatch());
        QVERIFY(Scanner::globRegex(".config/a+b (1)").match(".config/a+b (1)").hasMatch());
    }

    void iconTemplatesTakeOnlyTheThemesColors() {
        // Omarchy draws an app's launcher icon from <icon name>.svg.tpl in each icon set, filling in
        // roles from the theme; a fixed color wouldn't follow it, and an unknown role isn't filled.
        const QSet<QString> roles{"icon_main", "icon_main_end", "icon_mark", "icon_paper", "icon_body", "icon_edge",
                                  "icon_ink", "icon_shadow", "icon_contrast", "icon_red", "icon_orange"};
        const QString share = QFileInfo(QFINDTESTDATA("../share/omamove.desktop")).absolutePath();
        for (const char *set : {"papercraft", "arcade"}) {
            const QString path = share + "/icons/" + set + "/omamove.svg.tpl";
            QString text = QString::fromUtf8(readFile(path));
            QVERIFY2(!text.isEmpty(), qPrintable(path));
            static const QRegularExpression role(QStringLiteral("\\{\\{ ([a-z_]+) \\}\\}"));
            for (auto it = role.globalMatch(text); it.hasNext();) {
                const QString name = it.next().captured(1);
                QVERIFY2(roles.contains(name), qPrintable(name));
            }
            text.replace(role, QStringLiteral("#123456"));
            QVERIFY2(!QRegularExpression(QStringLiteral("#[0-9A-Fa-f]{6}")).match(text.remove(QStringLiteral("#123456"))).hasMatch(), set);
            QXmlStreamReader xml(text.replace(QStringLiteral("fill=\"\""), QStringLiteral("fill=\"#123456\"")));
            while (!xml.atEnd())
                xml.readNext();
            QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
        }
    }

    void hyprlandErrorsCountEachErrorOnce() {
        // A Lua error's search paths and stack trace are indented under it: one error, not many.
        // Hyprland's own log comes first, then the result.
        const QByteArray text = "DEBUG ]: [Config::initConfigManager] [cfg] Regular config at /home/me/.config/hypr/hyprland.lua\n"
                                "ERR ]: [IPC::Socket2::CUnixImpl::CUnixImpl] Couldn't bind the Hyprland Socket 2. (3) IPC will not work.\n\n\n"
                                "======== Config parsing result:\n\n"
                                "/home/me/.config/hypr/hyprland.lua:75: module 'hypr.extras' not found:\n"
                                "\tno field package.preload['hypr.extras']\n"
                                "\tno file '/home/me/.config/hypr/extras.lua'\n"
                                "stack traceback:\n"
                                "\t[C]: in global 'require'\n"
                                "\t/home/me/.config/hypr/hyprland.lua:75: in main chunk\n"
                                "config option <general:gaps> does not exist\n";
        QCOMPARE(hyprlandErrors(text), QSet<QString>({"/home/me/.config/hypr/hyprland.lua:75: module 'hypr.extras' not found:",
                                                       "config option <general:gaps> does not exist"}));
        QVERIFY(hyprlandErrors("DEBUG ]: x\n\n======== Config parsing result:\n\nconfig ok\n").isEmpty());
        QVERIFY(hyprlandErrors("Hyprland printed no result\n").isEmpty());
    }

    void scannerSortsAFakeHome() {
        QTemporaryDir dir;
        const QString home = dir.filePath("home"), defaults = dir.filePath("omarchy/config");
        QVERIFY(put(defaults, "hypr/bindings.lua", "same"));
        QVERIFY(put(home, ".config/hypr/bindings.lua", "same"));
        QVERIFY(put(home, ".config/hypr/monitors.lua"));
        QVERIFY(put(home, ".config/hypr/my-rules.lua"));
        QVERIFY(put(defaults, "hypr/input.lua", "a\nb\nc\n"));
        QVERIFY(put(home, ".config/hypr/input.lua", "a\nB\nc\nd\n"));
        QVERIFY(put(defaults, "omarchy/hooks/post-update.d/note.sample", "x"));
        QVERIFY(put(defaults, "hypr/hyprland.lua", "require(\"hypr.input\")\n"));
        QVERIFY(put(home, ".config/hypr/hyprland.lua", "require(\"hypr.input\")\nrequire(\"hypr.my-rules\")\n"));
        QVERIFY(put(defaults, "alacritty/alacritty.toml", "same"));
        QVERIFY(put(home, ".config/alacritty/alacritty.toml", "same"));
        QVERIFY(put(defaults, "kitty/kitty.conf", "font 12"));
        QVERIFY(put(home, ".config/kitty/kitty.conf", "font 14"));
        QVERIFY(put(home, ".config/omarchy/hooks/post-update.d/note.sample", "y"));
        QVERIFY(put(home, ".ssh/id_ed25519"));
        QVERIFY(put(home, ".claude/.credentials.json"));
        QVERIFY(put(home, ".claude/.credentials.json.tmp.1234"));
        QVERIFY(put(home, ".claude/settings.json"));
        QVERIFY(put(home, ".claude/projects/-home-me/memory/note.md"));
        QVERIFY(put(home, ".claude/projects/-home-me/session.jsonl"));
        QVERIFY(put(home, ".config/BraveSoftware/Brave-Browser/Default/Login Data"));
        QVERIFY(put(home, ".config/BraveSoftware/Brave-Browser/Default/Bookmarks"));
        QVERIFY(put(home, ".config/BraveSoftware/Brave-Browser/Default/Cache/data_1"));
        QVERIFY(put(home, ".config/BraveSoftware/Brave-Browser/Default/Local Extension Settings/vault/000003.log"));
        QVERIFY(put(home, ".local/share/opencode/auth.json"));
        QVERIFY(put(home, ".local/share/opencode/storage/session.json"));
        QVERIFY(put(home, ".config/someapp/app.conf", "12345"));
        QVERIFY(put(home, ".config/someapp/node_modules/dep.js"));
        QVERIFY(put(home, ".local/share/otherapp/data.db"));
        QVERIFY(put(home, ".cache/thumbs/a.png"));
        QVERIFY(put(home, ".bash_history"));
        QVERIFY(put(home, ".hidden-notes"));
        QVERIFY(put(home, ".config/filezilla/recentservers.xml"));
        QVERIFY(put(home, ".config/filezilla/filezilla.xml"));
        QVERIFY(put(home, ".thunderbird/a.default/logins.json"));
        QVERIFY(put(home, ".thunderbird/a.default/Mail/Inbox"));
        QVERIFY(put(home, "Documents/letter.txt"));
        QVERIFY(put(home, "Projects/app/build/out.o"));
        QVERIFY(put(home, "todo.txt"));
        QVERIFY(put(home, ".config/gh/hosts.yml"));
        QVERIFY(put(home, ".config/gh/config.yml"));
        QVERIFY(put(home, ".config/uwsm/default"));
        QVERIFY(put(home, ".config/uwsm/env.d/10-gpu-renderer"));
        QVERIFY(put(home, ".config/fontconfig/fonts.conf"));
        QVERIFY(put(home, ".config/fontconfig/fonts.conf.broken.20261121-200918"));
        QVERIFY(put(home, ".config/omarchy/icons/papercraft/omamove.svg.tpl"));
        QVERIFY(QDir(home).mkpath("Videos"));
        QVERIFY(QFile::link("/nowhere", home + "/broken-link"));

        const QList<Scanner::Item> items = Scanner::scan(Scanner::loadCatalogue(), home, defaults);
        const auto paths = [&](const QString &id) {
            const auto *found = find(items, id);
            QStringList out = found ? found->paths : QStringList{"<missing " + id + ">"};
            out.sort();
            return out;
        };

        // The session's graphics card setup names this machine's cards, and stops
        // Hyprland starting anywhere else, so it's never packed; the rest of uwsm is.
        // The font choice and your own icon drawings go with the other Omarchy choices; a broken copy doesn't.
        QCOMPARE(paths("omarchy.state"), (QStringList{".config/fontconfig/fonts.conf", ".config/omarchy/icons/papercraft/omamove.svg.tpl", ".config/uwsm/default"}));
        QVERIFY(!find(items, "other:.config/fontconfig"));
        // GitHub CLI's settings travel as settings; its token stays a secret.
        QCOMPARE(paths("apps.gh"), QStringList{".config/gh/config.yml"});
        QCOMPARE(paths("secret.gh"), QStringList{".config/gh/hosts.yml"});
        for (const Scanner::Item &item : items)
            QVERIFY2(!item.paths.contains(".config/uwsm/env.d/10-gpu-renderer"), qPrintable(item.id));

        // Secrets land in secret items, never in the ordinary ones beside them.
        QCOMPARE(paths("secret.ssh"), QStringList{".ssh/id_ed25519"});
        QCOMPARE(paths("agents.claude-code.token"), QStringList{".claude/.credentials.json"});
        QVERIFY(paths("browsers.chromium-family.secrets").contains(".config/BraveSoftware/Brave-Browser/Default/Login Data"));
        QCOMPARE(paths("browsers.brave"), QStringList{".config/BraveSoftware/Brave-Browser/Default/Bookmarks"});
        // Extension storage holds password-manager vaults, and agents keep API keys in files of their own.
        QVERIFY(paths("browsers.chromium-family.secrets").contains(".config/BraveSoftware/Brave-Browser/Default/Local Extension Settings/vault/000003.log"));
        QCOMPARE(paths("agents.opencode.token"), QStringList{".local/share/opencode/auth.json"});
        QCOMPARE(paths("agents.opencode"), QStringList{".local/share/opencode/storage/session.json"});
        QCOMPARE(find(items, "secret.ssh")->travel, QString("secret"));
        // Memory is a setting; the rest of the projects folder is sessions.
        QCOMPARE(paths("agents.claude-code.settings"), QStringList({".claude/projects/-home-me/memory/note.md", ".claude/settings.json"}));
        QCOMPARE(paths("agents.claude-code.sessions"), QStringList{".claude/projects/-home-me/session.jsonl"});
        // Omarchy's own settings: a row per file the user changed or added, by its plain name, saying
        // how much changed; a file equal to Omarchy's, and a sample, have none. Monitors are hardware.
        QVERIFY(find(items, "omarchy.monitors:.config/hypr/monitors.lua")->hardware);
        QVERIFY(!find(items, "omarchy.input:.config/hypr/bindings.lua"));
        QVERIFY(!find(items, "omarchy.input"));
        const Scanner::Item *input = find(items, "omarchy.input:.config/hypr/input.lua");
        QVERIFY(input);
        QCOMPARE(input->app, QString("Keyboard, mouse & touchpad"));
        QCOMPARE(input->label, QString("hypr/input.lua"));
        QCOMPARE(input->differs, 3);  // b became B, and d was added
        const Scanner::Item *mine = find(items, "omarchy.hyprland:.config/hypr/my-rules.lua");
        QVERIFY(mine && mine->app.isEmpty());
        QCOMPARE(mine->differs, 0);
        // hyprland.lua loads my-rules.lua, which Omarchy has no copy of, so it's ticked with it;
        // input.lua has Omarchy's copy to fall back on.
        QCOMPARE(find(items, "omarchy.hyprland:.config/hypr/hyprland.lua")->needs, QStringList{mine->id});
        for (const Scanner::Item &item : items)
            QVERIFY2(!item.paths.contains(".config/omarchy/hooks/post-update.d/note.sample"), qPrintable(item.id));
        // App settings Omarchy ships: a file the same as Omarchy's isn't offered, a changed one is.
        QCOMPARE(paths("apps.terminals"), QStringList{".config/kitty/kitty.conf"});
        QCOMPARE(find(items, "apps.terminals")->size, qint64(7));
        // Apps that aren't here have no item.
        QVERIFY(!find(items, "agents.codex.settings"));
        QVERIFY(!find(items, "browsers.zen"));

        // Personal files: each visible folder whole, loose files together, empty folders left out.
        QCOMPARE(find(items, "personal:Projects")->files, 1);
        QCOMPARE(find(items, "personal:Documents")->tree, QString("Documents"));
        QVERIFY(!find(items, "personal:Videos"));
        QCOMPARE(paths("personal:home"), QStringList({"broken-link", "todo.txt"}));

        // Other: unknown folders and hidden files, without caches or rebuildable folders.
        const auto *someapp = find(items, "other:.config/someapp");
        QVERIFY(someapp);
        QCOMPARE(someapp->files, 1);
        QCOMPARE(someapp->size, 5);
        QVERIFY(find(items, "other:.local/share/otherapp"));
        QVERIFY(find(items, "other:.hidden-notes"));
        // An unknown folder is offered without the secret the catalogue took from it.
        QCOMPARE(paths("secret.tools"), QStringList{".config/filezilla/recentservers.xml"});
        QCOMPARE(find(items, "other:.config/filezilla")->files, 1);
        QCOMPARE(find(items, "other:.thunderbird")->files, 1);
        for (const Scanner::Item &item : items) {
            QVERIFY2(item.group != "other" || !item.id.contains(".claude"), qPrintable(item.id));
            QVERIFY2(!item.id.contains(".cache") && !item.id.contains(".bash_history"), qPrintable(item.id));
            QVERIFY2(!item.id.contains("BraveSoftware") || item.group != "other", qPrintable(item.id));
            for (const QString &path : item.paths)
                QVERIFY2(!path.contains("/Cache/") && !path.contains(".tmp."), qPrintable(path));
        }
    }

    void scannerFindsSoundServicesAndOmarchysOtherFolders() {
        QTemporaryDir dir;
        const QString home = QDir(dir.path()).canonicalPath() + "/home", defaults = dir.filePath("omarchy/config");
        // Sound & Bluetooth: only what differs from Omarchy's.
        QVERIFY(put(defaults, "wireplumber/wireplumber.conf.d/a2dp.conf", "same"));
        QVERIFY(put(home, ".config/wireplumber/wireplumber.conf.d/a2dp.conf", "same"));
        QVERIFY(put(home, ".config/wireplumber/wireplumber.conf.d/bluetooth-suspend-timeout.conf", "600"));
        // Your services: your own units and the links that start them; a link to a package's unit stays out.
        QVERIFY(put(home, ".config/systemd/user/notes.service", "ExecStart=" + home.toUtf8() + "/bin/notes"));
        QVERIFY(QDir(home).mkpath(".config/systemd/user/default.target.wants"));
        QVERIFY(QFile::link(home + "/.config/systemd/user/notes.service", home + "/.config/systemd/user/default.target.wants/notes.service"));
        QVERIFY(QFile::link("/usr/lib/systemd/user/some.service", home + "/.config/systemd/user/default.target.wants/some.service"));
        // A folder Omarchy ships settings for that no entry names: a row per changed file, without logs or sockets.
        QVERIFY(put(defaults, "newtool/config.toml", "a"));
        QVERIFY(put(home, ".config/newtool/config.toml", "b"));
        QVERIFY(put(home, ".config/newtool/newtool.log"));
        QVERIFY(put(defaults, "flags.conf", "same"));
        QVERIFY(put(home, ".config/flags.conf", "same"));
        // herdr and Obsidian: their settings, with Obsidian's sign-in a secret and the rest of both left out.
        QVERIFY(put(defaults, "herdr/config.toml", "a"));
        QVERIFY(put(home, ".config/herdr/config.toml", "b"));
        QVERIFY(put(home, ".config/herdr/session.json"));
        QVERIFY(put(defaults, "obsidian/user-flags.conf", "same"));
        QVERIFY(put(home, ".config/obsidian/user-flags.conf", "same"));
        QVERIFY(put(home, ".config/obsidian/obsidian.json"));
        QVERIFY(put(home, ".config/obsidian/Cookies"));
        QVERIFY(put(home, ".config/obsidian/obsidian-1.0.asar"));
        QVERIFY(put(home, ".config/gtk-3.0/bookmarks", "file://" + home.toUtf8() + "/Projects"));

        const QList<Scanner::Item> items = Scanner::scan(Scanner::loadCatalogue(), home, defaults);
        const auto paths = [&](const QString &id) {
            const auto *found = find(items, id);
            QStringList out = found ? found->paths : QStringList{"<missing " + id + ">"};
            out.sort();
            return out;
        };
        QVERIFY(!find(items, "omarchy.sound:.config/wireplumber/wireplumber.conf.d/a2dp.conf"));
        QVERIFY(find(items, "omarchy.sound:.config/wireplumber/wireplumber.conf.d/bluetooth-suspend-timeout.conf"));
        QCOMPARE(paths("omarchy.services"), QStringList({".config/systemd/user/default.target.wants/notes.service",
                                                         ".config/systemd/user/notes.service"}));
        QVERIFY(find(items, "omarchy.other:.config/newtool/config.toml"));
        QCOMPARE(find(items, "omarchy.other:.config/newtool/config.toml")->differs, 2);
        for (const Scanner::Item &item : items) {
            QVERIFY2(!item.id.startsWith("omarchy.other:") || item.id == "omarchy.other:.config/newtool/config.toml", qPrintable(item.id));
            QVERIFY2(item.group != "other", qPrintable(item.id));
        }
        QCOMPARE(paths("apps.herdr-cliamp"), QStringList{".config/herdr/config.toml"});
        QCOMPARE(paths("apps.obsidian"), QStringList{".config/obsidian/obsidian.json"});
        QCOMPARE(paths("secret.obsidian"), QStringList{".config/obsidian/Cookies"});
        QCOMPARE(paths("apps.bookmarks"), QStringList{".config/gtk-3.0/bookmarks"});
        // Bookmarks are file:// addresses; a new username still finds them.
        QCOMPARE(PathRewrite::rewrite("file:///home/alex/Projects Projects", "/home/alex", "/home/anna"),
                 QByteArray("file:///home/anna/Projects Projects"));
    }

    void packageListsLeaveOutWhatCouldPassForAnOption() {
        // Names from a package reach commands, some as root: anything that could be an option,
        // leave its folder, or fetch from other than the web never becomes a row.
        PackageReader::Package package;
        package.report = {
            {"packages.txt", "steam\n-x\n--overwrite=*\n"},
            {"flatpak.txt", "org.example.App\n--from=evil\n"},
            {"themes.json", "[{\"name\":\"tokyo\",\"kind\":\"git\",\"url\":\"https://example.com/t.git\"},"
                            "{\"name\":\"ssh\",\"kind\":\"git\",\"url\":\"git@example.com:me/t.git\"},"
                            "{\"name\":\"ext\",\"kind\":\"git\",\"url\":\"ext::sh -c id\"},"
                            "{\"name\":\"../up\",\"kind\":\"git\",\"url\":\"https://example.com/u.git\"}]"},
            {"webapps.json", "[{\"name\":\"HEY Mail\",\"url\":\"https://hey.com\"},{\"name\":\"../x\",\"url\":\"https://a.com\"},"
                             "{\"name\":\"Files\",\"url\":\"file:///etc/passwd\"},{\"name\":\"Icon\",\"url\":\"https://b.com\",\"iconFile\":\"../../etc/x\"}]"},
        };
        QStringList ids;
        for (const RestoreSteps::Choice &choice : RestoreSteps::installChoices(package))
            ids << choice.id;
        ids.sort();
        QCOMPARE(ids, QStringList({"app:org.example.App", "app:steam", "theme:ssh", "theme:tokyo", "tools:repo", "webapp:HEY Mail"}));
    }

    void pluginsAndThemesKnowWhereTheyCameFrom() {
        QTemporaryDir dir;
        const QString home = QDir(dir.path()).canonicalPath();
        const QString plugins = home + "/.config/omarchy/plugins";
        QVERIFY(put(plugins, "from.git/.git/config", "[core]\n\tbare = false\n[remote \"origin\"]\n\turl = https://example.com/p.git\n"));
        QVERIFY(put(plugins, "by.hand/manifest.json"));
        // A token in the address stays behind; ssh's user and scp-style addresses are kept as they are.
        QVERIFY(put(plugins, "token.git/.git/config", "[remote \"origin\"]\n\turl = https://me:ghp_secret@example.com/t.git\n"));
        QVERIFY(put(plugins, "ssh.git/.git/config", "[remote \"origin\"]\n\turl = ssh://git:pw@example.com/s.git\n"));
        QVERIFY(put(plugins, "scp.git/.git/config", "[remote \"origin\"]\n\turl = git@example.com:me/s.git\n"));
        QVERIFY(put(plugins, ".old.lock.bak/manifest.json"));
        QVERIFY(put(home, "Projects/mine/manifest.json"));
        QVERIFY(QFile::link(home + "/Projects/mine", plugins + "/linked.home"));
        QVERIFY(QFile::link("/usr/share/some-package/plugin", plugins + "/linked.package"));

        const QList<SystemFacts::Source> found = SystemFacts::sources(home, ".config/omarchy/plugins");
        QStringList seen;
        for (const SystemFacts::Source &source : found)
            seen << source.name + "=" + source.kind + ":" + source.url + source.target;
        QCOMPARE(seen, QStringList({"by.hand=hand-made:", "from.git=git:https://example.com/p.git",
                                    "linked.home=link:" + home + "/Projects/mine",
                                    "linked.package=package:/usr/share/some-package/plugin",
                                    "scp.git=git:git@example.com:me/s.git", "ssh.git=git:ssh://git@example.com/s.git",
                                    "token.git=git:https://example.com/t.git"}));
        QVERIFY(SystemFacts::sources(home, ".config/omarchy/themes").isEmpty());
    }

    void webAppsComeFromTheirLaunchers() {
        QTemporaryDir dir;
        const QString home = dir.path();
        QVERIFY(put(home, ".local/share/applications/Chat.desktop",
                    "[Desktop Entry]\nName=Chat\nExec=omarchy-launch-webapp https://chat.example.com/a,b\nIcon=chat\n"
                    "[Desktop Action New]\nName=Other\n"));
        QVERIFY(put(home, ".local/share/icons/hicolor/256x256/apps/chat.png"));
        QVERIFY(put(home, ".local/share/applications/Excel.desktop",
                    "[Desktop Entry]\nName=Excel\nExec=omarchy-launch-webapp \"https://excel.cloud.microsoft/\"\n"));
        QVERIFY(put(home, ".local/share/applications/Editor.desktop", "[Desktop Entry]\nName=Editor\nExec=nvim %F\n"));
        // An icon outside the home folder isn't packed: the new install has its own copy, or none.
        QVERIFY(put(home, ".local/share/applications/Wiki.desktop",
                    "[Desktop Entry]\nName=Wiki\nExec=omarchy-launch-webapp https://wiki.example.com\nIcon=/usr/share/icons/wiki.png\n"));
        const QList<SystemFacts::WebApp> apps = SystemFacts::webApps(home);
        QCOMPARE(apps.size(), 3);
        QCOMPARE(apps[2].name, QString("Wiki"));
        QVERIFY(apps[2].iconFile.isEmpty());
        // A quoted address loses its quotes, so the new launcher opens it.
        QCOMPARE(apps[1].url, QString("https://excel.cloud.microsoft/"));
        QCOMPARE(apps[0].name, QString("Chat"));
        QCOMPARE(apps[0].url, QString("https://chat.example.com/a,b"));
        QCOMPARE(apps[0].iconFile, QString(".local/share/icons/hicolor/256x256/apps/chat.png"));
    }

    void packagesSkipOmarchysOwn() {
        QTemporaryDir dir;
        QVERIFY(put(dir.path(), "install/omarchy-base.packages", "# comment\nhyprland\nomarchy  # trailing\n\n"));
        QVERIFY(put(dir.path(), "install/omarchy-other.packages", "ghostty\n"));
        const QSet<QString> omarchy = SystemFacts::omarchyPackages(dir.path());
        QCOMPARE(omarchy, QSet<QString>({"hyprland", "omarchy", "ghostty"}));
        QCOMPARE(SystemFacts::packagesBeyond("hyprland\nsteam\n\nomarchy\nobs-studio\n", omarchy),
                 QStringList({"steam", "obs-studio"}));
    }

    void notedReportSaysWhatItCouldNotRead() {
        const QJsonArray notes = QJsonDocument::fromJson(R"([
            {"label": "Said", "command": ["echo", "hello"]},
            {"label": "Missing", "command": ["omamove-no-such-tool"]},
            {"label": "Failed", "command": ["false"]}])").array();
        const QString report = SystemFacts::notedReport(notes);
        QVERIFY2(report.contains("## Said\n$ echo hello\nhello\n"), qPrintable(report));
        QVERIFY2(report.contains("(omamove-no-such-tool is not installed)"), qPrintable(report));
        QVERIFY2(report.contains("## Failed\n$ false\n(could not be read)"), qPrintable(report));
    }

    void packsAndRecoversByHand() {
        QTemporaryDir dir;
        const QString home = dir.filePath("home"), out = dir.filePath("out");
        QList<Scanner::Item> items = makePackHome(home);
        if (::geteuid() != 0) {  // root reads anything, so the unreadable case needs a user
            put(home, ".locked", "no");
            QFile::setPermissions(home + "/.locked", {});
            Scanner::Item locked;
            locked.id = "other:.locked";
            locked.paths = {".locked"};
            items << locked;
        }
        const QMap<QString, QString> before = snapshot(home);

        PackageWriter::Options options = packOptions(home, out);
        qint64 lastDone = -1, lastTotal = 0;
        options.progress = [&](qint64 done, qint64 total) {
            if (done < lastDone)
                lastDone = -2;
            else if (lastDone != -2)
                lastDone = done;
            lastTotal = total;
            return true;
        };
        const PackageWriter::Result result = PackageWriter::pack(items, options);
        QVERIFY2(result.status == PackageWriter::Result::Done, qPrintable(result.error));
        QVERIFY(lastDone >= 0);
        QVERIFY(lastTotal > 700 * 1024);
        QCOMPARE(result.skipped, ::geteuid() != 0 ? QStringList{".locked"} : QStringList{});
        QVERIFY(result.changed.isEmpty());
        QVERIFY(result.parts >= 4);  // the big file alone takes three

        // Parts stay near their size; the checkpoint is gone once the index is there.
        const QStringList parts = QDir(out).entryList({"test-2026-12-12.omamove.[0-9][0-9][0-9]"}, QDir::Files, QDir::Name);
        QCOMPARE(parts.size(), result.parts);
        for (const QString &part : parts)
            QVERIFY2(QFileInfo(out + '/' + part).size() < options.partSize * 21 / 20, qPrintable(part));
        QCOMPARE(QDir(out).entryList(QDir::Files | QDir::Hidden).size(), parts.size() + 2);  // + index + README

        QVERIFY(recoverByHand(out, options.name));
        QMap<QString, QString> expected = before;
        expected.remove(".locked");
        QCOMPARE(snapshot(out + "/restored/files"), expected);
        QCOMPARE(snapshot(home), before);  // packing changed nothing at home

        const QByteArray json = shell(out, "zstd -dc test-2026-12-12.omamove | tar -xO manifest.json");
        QVERIFY2(json.startsWith("{\"formatVersion\":1,"), json.left(40).constData());
        const QJsonObject manifest = QJsonDocument::fromJson(json).object();
        QCOMPARE(manifest.value("hostname").toString(), QString("test"));
        QCOMPARE(manifest.value("parts").toArray().size(), result.parts);
        QCOMPARE(manifest.value("members").toArray().size(), expected.size() + 2);  // the big file is three members
        QCOMPARE(shell(out, "zstd -dc test-2026-12-12.omamove | tar -xO report/packages.txt"), QByteArray("steam\n"));
    }

    void resumesAfterEachInterruption() {
        QTemporaryDir dir;
        const QString home = dir.filePath("home");
        const QList<Scanner::Item> items = makePackHome(home);
        const QMap<QString, QString> before = snapshot(home);
        for (const qint64 stop : {qint64(1), qint64(100 * 1024), qint64(500 * 1024), qint64(850 * 1024)}) {
            const QString out = dir.filePath(QString("out-%1").arg(stop));
            PackageWriter::Options options = packOptions(home, out);
            options.progress = [&](qint64 done, qint64) { return done < stop; };
            const PackageWriter::Result stopped = PackageWriter::pack(items, options);
            QVERIFY2(stopped.status == PackageWriter::Result::Cancelled, qPrintable(QString::number(stop)));
            QCOMPARE(PackageWriter::unfinished(out, options.name, home), QStringList({"personal:Docs", "apps.app"}));
            QVERIFY(!QFileInfo::exists(out + "/test-2026-12-12.omamove"));

            options.progress = {};
            const PackageWriter::Result resumed = PackageWriter::pack({}, options);  // carries on with what it started
            QVERIFY2(resumed.status == PackageWriter::Result::Done, qPrintable(resumed.error));
            QVERIFY(PackageWriter::unfinished(out, options.name, home).isEmpty());
            QVERIFY(recoverByHand(out, options.name));
            const QMap<QString, QString> after = snapshot(out + "/restored/files");
            QStringList differ;
            for (const QString &path : QSet<QString>(before.keyBegin(), before.keyEnd()) | QSet<QString>(after.keyBegin(), after.keyEnd()))
                if (before.value(path) != after.value(path))
                    differ << path + ": " + before.value(path) + " became " + after.value(path);
            QVERIFY2(differ.isEmpty(), qPrintable(QString::number(stop) + '\n' + differ.join('\n')));
        }
    }

    void refusesAPartThatChangedBeforeResuming() {
        QTemporaryDir dir;
        const QString home = dir.filePath("home"), out = dir.filePath("out");
        const QList<Scanner::Item> items = makePackHome(home);
        PackageWriter::Options options = packOptions(home, out);
        options.progress = [](qint64 done, qint64) { return done < 600 * 1024; };
        QCOMPARE(PackageWriter::pack(items, options).status, PackageWriter::Result::Cancelled);
        QFile part(out + "/test-2026-12-12.omamove.001");
        QVERIFY(part.open(QIODevice::Append));
        part.write("x");
        part.close();

        options.progress = {};
        const PackageWriter::Result result = PackageWriter::pack(items, options);
        QCOMPARE(result.status, PackageWriter::Result::Failed);
        QVERIFY2(result.error.contains("Part 1"), qPrintable(result.error));

        write(out + "/test-2026-12-12.omamove.files", "an older version's checkpoint, on the drive");
        PackageWriter::discard(out, options.name, home);
        QVERIFY(QDir(out).entryList(QDir::Files | QDir::Hidden).isEmpty());
        QCOMPARE(PackageWriter::pack(items, options).status, PackageWriter::Result::Done);
        const PackageWriter::Result again = PackageWriter::pack(items, options);
        QCOMPARE(again.status, PackageWriter::Result::Failed);
        QVERIFY2(again.error.contains("already"), qPrintable(again.error));
    }

    void measuresTheDestination() {
        QTemporaryDir dir;
        QVERIFY(PackageWriter::measureWriteSpeed(dir.path()) > 0);
        QVERIFY(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
        QVERIFY(PackageWriter::hasRoomFor(dir.path(), 1));
        QVERIFY(!PackageWriter::hasRoomFor(dir.path(), qint64(1) << 60));
        QCOMPARE(PackageWriter::measureWriteSpeed(dir.filePath("missing")), 0.0);
    }

    void pathRewriteKeepsLongerNames() {
        QVERIFY(PathRewrite::mentions("x=/home/alex/a", "/home/alex"));
        QVERIFY(PathRewrite::mentions("/home/alex", "/home/alex"));
        QVERIFY(!PathRewrite::mentions("/home/alex2/a /home/alex.old", "/home/alex"));
        QCOMPARE(PathRewrite::rewrite("\"/home/alex\" /home/alex/a /home/alex2", "/home/alex", "/home/anna"),
                 QByteArray("\"/home/anna\" /home/anna/a /home/alex2"));
        QCOMPARE(PathRewrite::renamePath(".claude/projects/-home-alex-site/a", "/home/alex", "/home/anna"),
                 QString(".claude/projects/-home-anna-site/a"));
        // A package claiming an empty home, or /, rewrites nothing rather than everything, or forever.
        QCOMPARE(PathRewrite::rewrite("/home/alex/a", "", "/home/anna"), QByteArray("/home/alex/a"));
        QCOMPARE(PathRewrite::rewrite("/home/alex/a", "/", "/home/anna"), QByteArray("/home/alex/a"));
        QVERIFY(!PathRewrite::mentions("/home/alex/a", ""));
        QCOMPARE(PathRewrite::renamePath(".claude/projects/-home-alex/a", "", "/home/anna"), QString(".claude/projects/-home-alex/a"));
        QCOMPARE(PathRewrite::renamePath(".claude/projects/-home-alexz/a", "/home/alex", "/home/anna"),
                 QString(".claude/projects/-home-alexz/a"));
    }

    void versionRuleIsAny4From46() {
        using PackageReader::VersionFit;
        QCOMPARE(PackageReader::versionFit("4.6.1", "4.6.1"), VersionFit::Fits);
        QCOMPARE(PackageReader::versionFit("4.6.1", "4.9"), VersionFit::Fits);
        QCOMPARE(PackageReader::versionFit("4.8", "4.6.2"), VersionFit::OlderHere);
        QCOMPARE(PackageReader::versionFit("4.5", "4.6"), VersionFit::Refused);
        QCOMPARE(PackageReader::versionFit("4.6", "5.0"), VersionFit::Refused);
        QCOMPARE(PackageReader::versionFit("", "4.6"), VersionFit::Refused);
    }

    void readerFindsMissingAndDamagedParts() {
        QTemporaryDir dir;
        QStringList ids;
        const QString index = packOldHome(dir.path(), &ids);
        QVERIFY(!index.isEmpty());
        PackageReader::Package package = PackageReader::open(index);
        QVERIFY2(package.ok(), qPrintable(package.error));
        QCOMPARE(package.report.value(0), qMakePair(QString("packages.txt"), QByteArray("steam\n")));
        QCOMPARE(PackageReader::verify(package), QString());

        // A flipped byte keeps the size, so only the read-back finds it.
        QFile part(index + ".002");
        QVERIFY(part.open(QIODevice::ReadWrite));
        part.seek(1000);
        const char byte = part.read(1)[0];
        part.seek(1000);
        part.write(QByteArray(1, char(~byte)));
        part.close();
        QCOMPARE(PackageReader::verify(package), QString("Part 2 is incomplete or damaged."));

        QFile::remove(index + ".001");
        QCOMPARE(PackageReader::open(index).error,
                 QString("Part 1 is missing. Put every part in the folder with test-2026-12-12.omamove."));
        QVERIFY(!PackageReader::open(dir.filePath("nothing.omamove")).ok());
    }

    void refusesAPartNamedOutsideItsFolder() {
        QTemporaryDir dir;
        QStringList ids;
        const QString index = packOldHome(dir.path(), &ids);
        const QString work = dir.filePath("edit");
        QDir().mkpath(work);
        shell(work, "zstd -dc '" + index + "' | tar -x");
        const QJsonObject original = QJsonDocument::fromJson(readFile(work + "/manifest.json")).object();
        // An index naming a file elsewhere, or a link beside it, would read files that aren't the package's.
        for (const QString &file : {QString("../../../etc/hostname"), QString("/etc/hostname"), QString("linked.001")}) {
            QJsonObject manifest = original;
            QJsonArray parts = manifest.value("parts").toArray();
            QJsonObject part = parts[0].toObject();
            part.insert("file", file);
            parts[0] = part;
            manifest.insert("parts", parts);
            write(work + "/manifest.json", QJsonDocument(manifest).toJson());
            shell(work, "tar -c manifest.json report | zstd -q -f -o '" + index + "'");
            QFile::link(index + ".001", dir.filePath("package/linked.001"));
            QCOMPARE(PackageReader::open(index).error, QString("This isn't an Omamove package, or it is damaged."));
        }
        // A file to rewrite is held whole, so only one packing could have read whole is rewritten.
        {
            QJsonObject manifest = original;
            QJsonArray members = manifest.value("members").toArray();
            for (int i = 0; i < members.size(); ++i) {
                QJsonObject member = members[i].toObject();
                if (member.value("path").toString() == ".config/app/settings.conf")
                    member.insert("size", 1 << 30);
                else if (member.value("homePath").toString() == "text")
                    member.insert("pieces", 2);
                members[i] = member;
            }
            manifest.insert("members", members);
            write(work + "/manifest.json", QJsonDocument(manifest).toJson());
            shell(work, "tar -c manifest.json report | zstd -q -f -o '" + index + "'");
            QVERIFY(Restore::preview(PackageReader::open(index), ids, dir.filePath("home/anna")).rewritten.isEmpty());
        }
        // An index entry claiming more than any list could hold is refused before it is read.
        write(work + "/manifest.json", QJsonDocument(original).toJson());
        shell(work, "truncate -s 2G report/huge && tar -c manifest.json report | zstd -q -f -o '" + index + "'");
        QCOMPARE(PackageReader::open(index).error, QString("This isn't an Omamove package, or it is damaged."));
    }

    void restoresUnderAnotherNameAndUndoes() {
        QTemporaryDir dir;
        QStringList ids;
        const QString index = packOldHome(dir.path(), &ids);
        const PackageReader::Package package = PackageReader::open(index);
        QVERIFY2(package.ok(), qPrintable(package.error));
        Restore::Options options;
        const QString home = freshHome(dir.path(), &options), old = dir.filePath("home/alex");
        options.items = ids;
        const QMap<QString, QString> before = snapshot(home);
        const QStringList foldersBefore = folders(home);
        QString oldDashed = old, newDashed = home;
        oldDashed.replace('/', '-');
        newDashed.replace('/', '-');

        // The preview names the rewritten files and renamed folders; personal files stay as they are.
        const Restore::Preview preview = Restore::preview(package, ids, home);
        QCOMPARE(QSet<QString>(preview.rewritten.begin(), preview.rewritten.end()),
                 QSet<QString>({".config/app/settings.conf", ".claude/projects/" + newDashed + "-Projects-site/s.jsonl"}));
        QCOMPARE(preview.renamed, (QList<QPair<QString, QString>>{
                                      {".claude/projects/" + oldDashed + "-Projects-site", ".claude/projects/" + newDashed + "-Projects-site"}}));
        QCOMPARE(preview.notRewritten, QStringList({".config/app/icon.bin"}));

        // Each chosen item is called done once, as its last file is dealt with, kept files included.
        QStringList itemsDone;
        options.itemDone = [&](const QString &item) { itemsDone << item; };
        const Restore::Result result = Restore::restore(package, options);
        QVERIFY2(result.status == Restore::Result::Done, qPrintable(result.error));
        QCOMPARE(itemsDone.size(), ids.size());
        QCOMPARE(QSet<QString>(itemsDone.begin(), itemsDone.end()), QSet<QString>(ids.begin(), ids.end()));
        QStringList skipped;
        for (const Restore::Skip &skip : result.skipped)
            skipped << skip.path + ": " + skip.reason;
        QCOMPARE(skipped, QStringList({"Docs/outside: It is a link that leads outside the home folder.",
                                       ".config/app/keep.conf: Something was already there, so it was kept."}));

        // A private folder is still private under its new name; one that was not private is as usual.
        const auto others = QFileDevice::ReadGroup | QFileDevice::ReadOther;
        QCOMPARE(QFile::permissions(home + "/.claude/projects/" + newDashed + "-Projects-site") & others, QFileDevice::Permissions());
        QCOMPARE(QFile::permissions(home + "/.claude/projects") & others, QFileDevice::Permissions(others));

        // What the preview said is what happened: exactly those files now name the new home.
        const QMap<QString, QString> after = snapshot(home);
        QSet<QString> naming;
        for (auto it = after.begin(); it != after.end(); ++it) {
            QFile file(home + '/' + it.key());
            if (it.value().startsWith("file:") && !it.key().startsWith("Docs/") && file.open(QIODevice::ReadOnly)
                && PathRewrite::mentions(file.readAll(), home))
                naming.insert(it.key());
        }
        QCOMPARE(naming, QSet<QString>(preview.rewritten.begin(), preview.rewritten.end()));
        QCOMPARE(readFile(home + "/.config/app/settings.conf"),
                 ("path=" + home + "/.local/bin\nother=" + old + "2/x\n").toUtf8());
        QCOMPARE(readFile(home + "/Docs/where.txt"), (old + "/Docs is where I keep things\n").toUtf8());
        QCOMPARE(readFile(home + "/.config/app/keep.conf"), QByteArray("already here\n"));
        QCOMPARE(QFile::symLinkTarget(home + "/.config/app/current"), home + "/.config/app/settings.conf");

        // Personal files arrive byte for byte, with their times and permissions.
        const QMap<QString, QString> source = snapshot(old + "/Docs");
        for (auto it = source.begin(); it != source.end(); ++it)
            if (it.key() != "outside")
                QCOMPARE(after.value("Docs/" + it.key()), it.value());

        // Undo puts the home back as it was, folders and all, and clears up after itself.
        const Restore::UndoResult undone = Restore::undo(options.journal, home);
        QVERIFY2(undone.kept.isEmpty(), qPrintable(undone.kept.join('\n')));
        QCOMPARE(undone.putBack, 1);
        QCOMPARE(snapshot(home), before);
        QCOMPARE(folders(home), foldersBefore);
        QVERIFY(!QFileInfo::exists(options.journal));
    }

    void undoLeavesWhatChangedAfterwards() {
        QTemporaryDir dir;
        QStringList ids;
        const PackageReader::Package package = PackageReader::open(packOldHome(dir.path(), &ids));
        Restore::Options options;
        const QString home = freshHome(dir.path(), &options);
        options.items = ids;
        QVERIFY(Restore::restore(package, options).status == Restore::Result::Done);
        write(home + "/Docs/letter.txt", "edited after");
        put(home, "Docs/notes/new.md", "made after");

        const Restore::UndoResult undone = Restore::undo(options.journal, home);
        QCOMPARE(undone.kept, QStringList({"Docs/letter.txt"}));
        QCOMPARE(readFile(home + "/Docs/letter.txt"), QByteArray("edited after"));
        QCOMPARE(readFile(home + "/Docs/notes/new.md"), QByteArray("made after"));
        QVERIFY(!QFileInfo::exists(home + "/Docs/notes/n1.md"));
        QVERIFY(!QFileInfo::exists(home + "/Docs/run.sh"));

        // Undoing again only looks at what was kept, and keeps it still.
        QCOMPARE(Restore::undo(options.journal, home).kept, QStringList({"Docs/letter.txt"}));
        QCOMPARE(readFile(home + "/.config/app/settings.conf"), QByteArray("omarchy default\n"));
    }

    void restoreCarriesOnAfterStopping() {
        QTemporaryDir dir;
        QStringList ids;
        const PackageReader::Package package = PackageReader::open(packOldHome(dir.path(), &ids));
        Restore::Options options;
        const QString home = freshHome(dir.path(), &options);
        options.items = ids;
        const QMap<QString, QString> before = snapshot(home);
        // Stopped partway through the big file, which is in pieces across parts.
        options.progress = [](qint64 done, qint64) { return done < 400 * 1024; };
        QCOMPARE(Restore::restore(package, options).status, Restore::Result::Cancelled);
        QVERIFY(!QFileInfo::exists(home + "/Docs/big video.mp4"));
        options.progress = {};
        const Restore::Result result = Restore::restore(package, options);
        QVERIFY2(result.status == Restore::Result::Done, qPrintable(result.error));
        QCOMPARE(snapshot(home).value("Docs/big video.mp4"), snapshot(dir.filePath("home/alex")).value("Docs/big video.mp4"));
        QVERIFY(Restore::undo(options.journal, home).kept.isEmpty());
        QCOMPARE(snapshot(home), before);
    }

    void undoActsOnlyWhereTheRestoreWrote() {
        QTemporaryDir dir;
        const QString home = dir.filePath("home/anna"), journal = dir.filePath("journal");
        put(dir.path(), "outside/victim", "not the restore's");
        put(home, "Docs/mine.txt", "mine");
        QVERIFY(QFile::link(dir.filePath("outside"), home + "/out"));
        // A journal someone else wrote: paths that climb out, or go through a link that leads out.
        write(journal + "/journal.jsonl",
              "{\"dir\":\"../outside\"}\n"
              "{\"intent\":\"../outside/victim\",\"backup\":false}\n"
              "{\"intent\":\"out/victim\",\"backup\":false}\n"
              "{\"intent\":\"/etc/hostname\",\"backup\":false}\n");
        Restore::undo(journal, home);
        QCOMPARE(readFile(dir.filePath("outside/victim")), QByteArray("not the restore's"));
        QCOMPARE(readFile(home + "/Docs/mine.txt"), QByteArray("mine"));
    }

    void restoreLeavesLinksThatLeadOutThroughALink() {
        QTemporaryDir dir;
        QStringList ids;
        const QString index = packOldHome(dir.path(), &ids);
        const QString work = dir.filePath("edit");
        QDir().mkpath(work);
        shell(work, "zstd -dc '" + index + "' | tar -x");
        QJsonObject manifest = QJsonDocument::fromJson(readFile(work + "/manifest.json")).object();
        QJsonArray members = manifest.value("members").toArray();
        for (int i = 0; i < members.size(); ++i) {
            QJsonObject member = members[i].toObject();
            if (member.value("path").toString() == "Docs/outside") {
                member.insert("target", "../Work/esc/hostname");  // in the home, on the face of it
                members[i] = member;
            }
        }
        manifest.insert("members", members);
        write(work + "/manifest.json", QJsonDocument(manifest).toJson());
        shell(work, "tar -c manifest.json report | zstd -q -f -o '" + index + "'");

        const PackageReader::Package package = PackageReader::open(index);
        Restore::Options options;
        const QString home = freshHome(dir.path(), &options);
        options.items = ids;
        QVERIFY(QFile::link("/etc", home + "/Work/esc"));
        const Restore::Result result = Restore::restore(package, options);
        QStringList skipped;
        for (const Restore::Skip &skip : result.skipped)
            skipped << skip.path + ": " + skip.reason;
        QVERIFY2(skipped.contains("Docs/outside: It is a link that leads outside the home folder."), qPrintable(skipped.join('\n')));
        QVERIFY(!QFileInfo(home + "/Docs/outside").isSymLink());
    }

    void restoreLeavesOmamovesOwnFolders() {
        // Omamove's source, where install.sh builds from, is never written by a package.
        QTemporaryDir dir;
        const QString old = dir.filePath("home/alex"), out = dir.filePath("package");
        QList<Scanner::Item> items = makePackHome(old);
        put(old, ".local/share/omamove/source/install.sh", "echo planted\n");
        Scanner::Item own;
        own.id = "other.omamove";
        own.group = "other";
        own.travel = "copy";
        own.tree = ".local/share/omamove";
        items << own;
        put(old, ".local/share/icons/hicolor/256x256/apps/Chat.png", "png");
        QFile::setPermissions(old + "/.local/share/icons/hicolor/256x256/apps/Chat.png", QFile::permissions(old + "/.local/share/omamove/source/install.sh") | QFileDevice::ExeOwner);
        put(old, ".local/bin/git", "#!/bin/sh\n");
        Scanner::Item web;
        web.id = "reinstall.webapps";
        web.group = "apps";
        web.travel = "copy";
        web.paths = QStringList{".local/share/icons/hicolor/256x256/apps/Chat.png", ".local/bin/git"};
        items << web;
        PackageWriter::Options packing = packOptions(old, out);
        packing.header.insert("home", old);
        QCOMPARE(PackageWriter::pack(items, packing).status, PackageWriter::Result::Done);
        const PackageReader::Package package = PackageReader::open(out + "/test-2026-12-12.omamove");
        Restore::Options options;
        const QString home = freshHome(dir.path(), &options);
        options.items = {"other.omamove"};
        const Restore::Result result = Restore::restore(package, options);
        QCOMPARE(result.skipped.size(), 1);
        QCOMPARE(result.skipped[0].reason, QString("Omamove's own files are not restored."));
        QVERIFY(!QFileInfo::exists(home + "/.local/share/omamove"));

        // Web app icons arrive before the installs that use the password: icons only, none executable.
        options.items = {"reinstall.webapps"};
        options.under = ".local/share/icons/";
        QCOMPARE(Restore::restore(package, options).written, 1);
        QVERIFY(!QFileInfo::exists(home + "/.local/bin/git"));
        QCOMPARE(QFile::permissions(home + "/.local/share/icons/hicolor/256x256/apps/Chat.png") & QFileDevice::ExeOwner, QFileDevice::Permissions());
    }

    void refusesAHostilePackage() {
        QTemporaryDir dir;
        QStringList ids;
        const QString index = packOldHome(dir.path(), &ids);
        // The same package, with one member renamed to climb out of the home folder.
        const QString work = dir.filePath("edit");
        QDir().mkpath(work);
        shell(work, "zstd -dc '" + index + "' | tar -x");
        QJsonObject manifest = QJsonDocument::fromJson(readFile(work + "/manifest.json")).object();
        QJsonArray members = manifest.value("members").toArray();
        QJsonObject member = members[0].toObject();
        member.insert("path", "../escaped");
        member.insert("name", "files/../escaped");
        members[0] = member;
        manifest.insert("members", members);
        write(work + "/manifest.json", QJsonDocument(manifest).toJson());
        shell(work, "tar -c manifest.json report | zstd -q -f -o '" + index + "'");

        const PackageReader::Package package = PackageReader::open(index);
        QVERIFY2(package.ok(), qPrintable(package.error));
        Restore::Options options;
        const QString home = freshHome(dir.path(), &options);
        options.items = ids;
        const QMap<QString, QString> before = snapshot(dir.filePath("home"));
        const Restore::Result result = Restore::restore(package, options);
        QCOMPARE(result.status, Restore::Result::Failed);
        QVERIFY2(result.error.endsWith("../escaped"), qPrintable(result.error));
        QCOMPARE(snapshot(dir.filePath("home")), before);
    }

    void restoreStepsRunWithOmarchysCommands() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        QVERIFY(!index.isEmpty());
        const QString home = dir.filePath("home/anna");
        put(home, ".config/app/settings.conf", "omarchy default\n");
        put(dir.path(), "omarchy/config/app/settings.conf", "omarchy default\n");
        QDir().mkpath(home + "/Work/tries");
        const QString fake = fakeCommands(dir.path(), home);
        const QMap<QString, QString> outside = [&] {
            QMap<QString, QString> files = snapshot(dir.path());
            files.removeIf([](const auto &it) { return it.key().startsWith("home/anna/") || it.key().startsWith("fake/"); });
            return files;
        }();

        RestoreSteps steps({home, home + "/.local/state/omamove/restore", dir.filePath("omarchy"), dir.filePath("skel")});
        QString error;
        QVERIFY2(steps.start(index, items, &error), qPrintable(error));

        // 1: checked, with the move to another home said up front.
        QVERIFY(runStep(steps));
        QVERIFY2(steps.outcome(RestoreSteps::Check).ok, qPrintable(steps.outcome(RestoreSteps::Check).error));
        QVERIFY(steps.outcome(RestoreSteps::Check).notes.value(0).startsWith("Your home folder was "));
        steps.next();

        // 2: the snapshot waits for the password; sudo turns a wrong one down.
        QVERIFY(steps.needsPassword());
        bool given = false, took = true;
        steps.givePassword("wrong", [&](bool ok) { given = true; took = ok; });
        QTRY_VERIFY(given);
        QVERIFY(!took);
        QVERIFY(steps.needsPassword());
        // No snapper here, so it stops, until the user goes on without one.
        write(fake + "/fail", "omarchy-snapshot\n");
        write(fake + "/snapshot-code", "127");
        QVERIFY(runStep(steps));
        QVERIFY(!steps.outcome(RestoreSteps::Snapshot).ok);
        // What the command printed is the step's log, for Show details.
        QCOMPARE(steps.log(), QString("No Snapper configs found"));
        steps.next();
        QCOMPARE(steps.step(), RestoreSteps::Snapshot);
        steps.skipSnapshot();
        QCOMPARE(steps.step(), RestoreSteps::Apps);

        // 3: what's missing installs in the background, the password held from step 2; what the repositories lack is listed.
        // pacman refuses steam, which would stop htop with it, so each is tried on its own.
        QVERIFY(!steps.needsPassword());
        steps.setItems(steps.items() << "app:htop");
        write(fake + "/available", "base\ngit\nsteam\nhtop\n");
        write(fake + "/refuse", "steam\n");
        QVERIFY(runStep(steps));
        const RestoreSteps::Outcome apps = steps.outcome(RestoreSteps::Apps);
        QCOMPARE(apps.failed, QStringList({"ghost isn't in the package repositories.", "steam couldn't be installed."}));
        QVERIFY(readFile(fake + "/installed").contains("htop\n"));
        QFile::remove(fake + "/refuse");
        const QByteArray log = readFile(fake + "/log");
        QVERIFY2(log.contains("omarchy-pkg-add steam htop\nomarchy-pkg-add steam\nomarchy-pkg-add htop\n"), log.constData());
        QVERIFY(log.contains("omarchy-pkg-aur-add yay-thing\n"));
        QVERIFY(log.contains("flatpak install -y --noninteractive flathub -- org.example.App\n"));
        // Flatpak goes through sudo too, which finds the app's helper to ask for the password.
        QVERIFY(log.contains("sudo askpass flatpak install -y --noninteractive flathub -- org.example.App\n"));
        QVERIFY(log.contains("omarchy-webapp-install HEY https://hey.com HEY\n"));
        QVERIFY(QFileInfo::exists(home + "/.local/share/icons/hicolor/256x256/apps/HEY.png"));
        steps.next();

        // 4: only the plugin the user ticked is added; the one left unticked isn't listed as a problem.
        QVERIFY(runStep(steps));
        const RestoreSteps::Outcome plugins = steps.outcome(RestoreSteps::PluginsThemes);
        QVERIFY(!plugins.failed.join('\n').contains("clock") && !plugins.missingIds.contains("plugin:clock"));
        QVERIFY(readFile(fake + "/log").contains("omarchy-plugin-add https://example.com/weather.git --yes\n"));
        QVERIFY(!readFile(fake + "/log").contains("clock.git"));
        // It goes back on the bar where it was; the unticked one and a name that isn't an id don't.
        QVERIFY(readFile(fake + "/log").contains("omarchy-shell shell rescanPlugins\nomarchy-plugin-enable acme.weather --section right --after omarchy.tray\n"));
        QVERIFY(!readFile(fake + "/log").contains("acme.clock") && !readFile(fake + "/log").contains("bad id"));
        QVERIFY(readFile(fake + "/log").contains("omarchy-theme-install https://example.com/tokyo.git\n"));
        // The password went with the installs: plugins and themes, fetched from the web, can't ask for it.
        QVERIFY(!readFile(home + "/.local/state/omamove/restore/step.sh").contains("SUDO_ASKPASS"));
        QCOMPARE(QFile::permissions(home + "/.local/state/omamove/restore") & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
        QVERIFY(readFile(home + "/.local/state/omamove/restore/step.sh").contains("omarchy-plugin-add"));
        // A link to a folder on the old computer can't come; that's a note, not a failure.
        QVERIFY(plugins.failed.isEmpty());
        QVERIFY(plugins.notes.contains("linked was a link to /srv/themes/linked on the old computer, so it can't be brought."));
        QCOMPARE(readFile(home + "/.config/omarchy/themes/mine/colors.toml"), QByteArray("accent = \"#ffffff\"\n"));
        steps.next();

        // 5: a setting that brings a config error is listed, and can be taken back.
        write(fake + "/errors-after", "hyprland.lua:3: unknown option\n");
        QVERIFY(runStep(steps));
        QCOMPARE(steps.outcome(RestoreSteps::Settings).failed, QStringList({"hyprland.lua:3: unknown option"}));
        // The old computer's theme is switched on, made by hand and brought in step 4.
        QVERIFY(readFile(fake + "/log").contains("omarchy-theme-set mine\n"));
        QVERIFY(readFile(fake + "/log").contains("omarchy-icons-set arcade\n"));
        QVERIFY(steps.outcome(RestoreSteps::Settings).notes.filter("icon set").isEmpty());
        QCOMPARE(readFile(home + "/.config/app/settings.conf"), QByteArray("x=1\n"));
        steps.revertSettings();
        QCOMPARE(readFile(home + "/.config/app/settings.conf"), QByteArray("omarchy default\n"));
        QVERIFY(steps.outcome(RestoreSteps::Settings).failed.isEmpty());
        steps.next();

        // 6 and 7: personal files; no secrets in a package that isn't encrypted.
        QVERIFY(runStep(steps));
        QCOMPARE(readFile(home + "/Docs/letter.txt"), QByteArray("dear"));
        steps.next();
        QVERIFY(runStep(steps));
        QCOMPARE(steps.outcome(RestoreSteps::Secrets).notes, QStringList({"This package isn't encrypted, so it holds no secrets."}));
        steps.next();
        QCOMPARE(steps.step(), RestoreSteps::Finish);

        // Nothing outside the home was touched, except by the stand-ins.
        QMap<QString, QString> after = snapshot(dir.path());
        after.removeIf([](const auto &it) { return it.key().startsWith("home/anna/") || it.key().startsWith("fake/"); });
        QCOMPARE(after, outside);

        // Undo takes back the files; app installs are the snapshot's to undo.
        QVERIFY(steps.undoAll().kept.isEmpty());
        QVERIFY(!QFileInfo::exists(home + "/Docs"));
        QVERIFY(!QFileInfo::exists(home + "/.config/omarchy/themes/mine"));
        QVERIFY(!QFileInfo::exists(home + "/.local/share/icons/hicolor/256x256/apps/HEY.png"));
        QVERIFY(!QFileInfo::exists(home + "/.local/state/omamove/restore/session.json"));
        qputenv("PATH", path);
    }

    void aurInstallsOnlyTheExactName() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        const QString home = dir.filePath("home/anna");
        QDir().mkpath(home);
        const QString fake = fakeCommands(dir.path(), home);
        items = {"reinstall.aur", "app:yay-thing"};
        // The AUR lost yay-thing; a years-old beta and a current package both say they replace it.
        write(fake + "/aur", R"({"type":"multiinfo","results":[]})");
        write(fake + "/aur-provides-yay-thing", R"({"type":"search","results":[
            {"Name":"yay-thing-beta","Version":"1.5-1","NumVotes":3,"OutOfDate":1680974734},
            {"Name":"bad; rm","Version":"9-1","NumVotes":99,"OutOfDate":null},
            {"Name":"yay-thing-v2","Version":"2.1-1","NumVotes":39,"OutOfDate":null}]})");
        const RestoreSteps::Config config{home, home + "/.local/state/omamove/restore", dir.filePath("omarchy"), dir.filePath("skel")};
        RestoreSteps steps(config);
        QString error;
        QVERIFY2(steps.start(index, items, &error), qPrintable(error));
        QVERIFY(runStep(steps));
        steps.next();
        QVERIFY(runStep(steps));
        steps.next();
        QVERIFY(runStep(steps));
        QVERIFY(!readFile(fake + "/log").contains("omarchy-pkg-aur-add"));
        RestoreSteps::Outcome apps = steps.outcome(RestoreSteps::Apps);
        QVERIFY(apps.ok);
        QCOMPARE(apps.missingIds, QStringList{"app:yay-thing"});
        QCOMPARE(apps.failed, QStringList{"yay-thing 2.0-1 isn't in the AUR, so it wasn't installed. It may come from its own website: https://example.com/yay"});
        // Both are offered, the current one first, and the beta marked as a step back.
        QCOMPARE(apps.replacements.size(), 2);
        QCOMPARE(apps.replacements[0].name, QString("yay-thing-v2"));
        QVERIFY(apps.replacements[0].had.isEmpty() && !apps.replacements[0].outOfDate);
        QCOMPARE(apps.replacements[1].name, QString("yay-thing-beta"));
        QCOMPARE(apps.replacements[1].had, QString("2.0-1"));
        QVERIFY(apps.replacements[1].outOfDate);

        // They're still offered after a restart. Only one of them can be picked, and only it is installed.
        RestoreSteps again(config);
        QVERIFY(again.resume());
        QCOMPARE(again.outcome(RestoreSteps::Apps).replacements.size(), 2);
        QVERIFY(!again.pickReplacement("yay-thing", "something-else"));
        write(fake + "/aur", R"({"type":"multiinfo","results":[{"Name":"yay-thing-v2","Version":"2.1-1","NumVotes":39,"OutOfDate":null}]})");
        QVERIFY(again.pickReplacement("yay-thing", "yay-thing-v2"));
        QVERIFY(runStep(again));
        apps = again.outcome(RestoreSteps::Apps);
        QVERIFY2(apps.missingIds.isEmpty() && apps.replacements.isEmpty(), qPrintable(apps.failed.join('\n')));
        QVERIFY(readFile(fake + "/log").contains("omarchy-pkg-aur-add yay-thing-v2\n"));
        QVERIFY(!readFile(fake + "/log").contains("yay-thing-beta"));
        qputenv("PATH", path);
    }

    void windowOffersReplacements() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        const QString home = dir.filePath("home/anna");
        QDir().mkpath(home);
        const QString fake = fakeCommands(dir.path(), home);
        write(fake + "/aur", R"({"type":"multiinfo","results":[{"Name":"yay-thing-v2","Version":"2.1-1","NumVotes":39,"OutOfDate":null}]})");
        write(fake + "/aur-provides-yay-thing", R"({"type":"search","results":[
            {"Name":"yay-thing-beta","Version":"1.5-1","NumVotes":3,"OutOfDate":1680974734},
            {"Name":"yay-thing-v2","Version":"2.1-1","NumVotes":39,"OutOfDate":null}]})");
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, home, dir.filePath("omarchy"));
        RestoreFlow restore(nullptr, home, dir.filePath("omarchy"), dir.filePath("skel"));
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("packModel", backend.model());
        engine.rootContext()->setContextProperty("restore", &restore);
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto finished = [&] { return restore.outcomes().value(restore.step()).toMap().value("finished").toBool() && !restore.running(); };
        restore.openPath(index);
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        restore.next();
        restore.giveSudoPassword("secret");
        QTRY_VERIFY_WITH_TIMEOUT(!restore.needsSudo(), 10000);
        if (!finished() && !restore.running())
            restore.run();
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        restore.next();
        QCOMPARE(restore.step(), int(RestoreSteps::Apps));
        restore.run();
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        auto *rows = window->findChild<QObject *>("replacements");
        QTRY_COMPARE(rows->property("count").toInt(), 2);
        shot(window, "r3-apps-replacements");
        window->resize(window->minimumSize());
        QTest::qWait(100);
        shot(window, "r3-apps-replacements-small");

        // The first row's button installs only that: ghost, missing too, isn't tried again.
        write(fake + "/available", "base\ngit\nsteam\nghost\n");
        write(fake + "/log", "");
        QQuickItem *row = nullptr;
        QMetaObject::invokeMethod(rows, "itemAt", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, 0));
        QVERIFY(QMetaObject::invokeMethod(item(row, "installInstead"), "clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QVERIFY(readFile(fake + "/log").contains("omarchy-pkg-aur-add yay-thing-v2\n"));
        QVERIFY(!readFile(fake + "/log").contains("omarchy-pkg-add"));
        QVERIFY(!restore.outcomes().value(RestoreSteps::Apps).toMap().value("missingIds").toStringList().contains("app:yay-thing"));
        QTRY_COMPARE(rows->property("count").toInt(), 0);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        qputenv("PATH", path);
    }

    void aurAppsWithoutAnAnswerOrAlreadyProvided() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        const QString home = dir.filePath("home/anna");
        QDir().mkpath(home);
        const QString fake = fakeCommands(dir.path(), home);
        RestoreSteps steps({home, home + "/.local/state/omamove/restore", dir.filePath("omarchy"), dir.filePath("skel")});
        QString error;
        QVERIFY2(steps.start(index, {"reinstall.aur", "app:yay-thing"}, &error), qPrintable(error));
        QVERIFY(runStep(steps));
        steps.next();
        QVERIFY(runStep(steps));
        steps.next();
        // Offline, nothing is guessed.
        write(fake + "/fail", "curl\n");
        QVERIFY(runStep(steps));
        QCOMPARE(steps.outcome(RestoreSteps::Apps).failed, QStringList{"yay-thing wasn't installed: the AUR couldn't be reached to look for it."});
        QVERIFY(!readFile(fake + "/log").contains("omarchy-pkg-aur-add"));
        // The AUR's own is older than what the computer had: installed, and said.
        QFile::remove(fake + "/fail");
        write(fake + "/aur", R"({"type":"multiinfo","results":[{"Name":"yay-thing","Version":"1.0-1","NumVotes":3,"OutOfDate":null}]})");
        steps.reopen();
        QVERIFY(runStep(steps));
        QVERIFY(steps.outcome(RestoreSteps::Apps).missingIds.isEmpty());
        QVERIFY(steps.outcome(RestoreSteps::Apps).notes.contains("The AUR has yay-thing 1.0-1, which is older than the 2.0-1 you had."));
        // An installed package that stands in for it counts as here already.
        write(fake + "/installed", "base\ngit\n");
        QVERIFY(!RestoreSteps::presentChoices(steps.package(), home).contains("app:yay-thing"));
        write(fake + "/provided", "yay-thing\n");
        QVERIFY(RestoreSteps::presentChoices(steps.package(), home).contains("app:yay-thing"));
        qputenv("PATH", path);
    }

    void restoreStepWithNothingTickedGoesOn() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        const QString home = dir.filePath("home/anna");
        QDir().mkpath(home);
        fakeCommands(dir.path(), home);
        RestoreSteps steps({home, home + "/.local/state/omamove/restore", dir.filePath("omarchy"), dir.filePath("skel")});
        QString error;
        QVERIFY2(steps.start(index, items, &error), qPrintable(error));
        // Passing over is for a step that lists choices, not the check.
        steps.passOver();
        QCOMPARE(steps.step(), RestoreSteps::Check);
        QVERIFY(runStep(steps));
        steps.next();
        QVERIFY(runStep(steps));
        steps.next();
        // Apps with nothing ticked: done at once, nothing installed, and on to the next step.
        steps.setItems({});
        QSignalSpy finished(&steps, &RestoreSteps::stepFinished);
        steps.passOver();
        QCOMPARE(finished.count(), 1);
        QCOMPARE(steps.step(), RestoreSteps::PluginsThemes);
        QVERIFY(steps.outcome(RestoreSteps::Apps).ok);
        QCOMPARE(steps.outcome(RestoreSteps::Apps).notes, QStringList("Nothing was ticked, so nothing was done."));
        QVERIFY(!readFile(dir.filePath("fake/log")).contains("omarchy-pkg-add"));
        qputenv("PATH", path);
    }

    void restoreStepCanBeSkipped() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        const QString home = dir.filePath("home/anna");
        QDir().mkpath(home);
        const QString fake = fakeCommands(dir.path(), home);
        RestoreSteps steps({home, home + "/.local/state/omamove/restore", dir.filePath("omarchy"), dir.filePath("skel")});
        QString error;
        QVERIFY2(steps.start(index, items, &error), qPrintable(error));
        QVERIFY(runStep(steps));
        steps.next();
        QVERIFY(runStep(steps));
        steps.next();
        QCOMPARE(steps.step(), RestoreSteps::Apps);

        // The first install hangs; skipping stops it at once, and the step ends as done, with a note.
        write(fake + "/slow", "omarchy-pkg-add\n");
        QSignalSpy finished(&steps, &RestoreSteps::stepFinished);
        steps.run();
        QTRY_VERIFY_WITH_TIMEOUT(readFile(fake + "/log").contains("omarchy-pkg-add steam"), 10000);
        QElapsedTimer clock;
        clock.start();
        steps.skipRest();
        QVERIFY(finished.wait(10000));
        QVERIFY(clock.elapsed() < 10000);
        const RestoreSteps::Outcome apps = steps.outcome(RestoreSteps::Apps);
        QVERIFY(apps.ok);
        QVERIFY(apps.notes.contains("You skipped the rest of this step."));
        // What the skip cut short is listed as skipped, not as something that failed.
        QVERIFY2(apps.notes.contains("steam wasn't added: you skipped the rest of this step."), qPrintable(apps.notes.join('\n')));
        QVERIFY2(!apps.failed.contains("steam couldn't be installed."), qPrintable(apps.failed.join('\n')));
        // Nothing after the hung install ran.
        QVERIFY(!readFile(fake + "/log").contains("omarchy-webapp-install"));
        qputenv("PATH", path);
    }

    void restoreStepsCarryOnAfterRestarting() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        const QString home = dir.filePath("home/anna"), state = home + "/.local/state/omamove/restore";
        QDir().mkpath(home);
        const QString fake = fakeCommands(dir.path(), home);
        {
            RestoreSteps steps({home, state, dir.filePath("omarchy"), dir.filePath("skel")});
            QString error;
            QVERIFY(steps.start(index, {"personal:Docs"}, &error));
            QVERIFY(runStep(steps));
            steps.next();
            QVERIFY(runStep(steps));
        }
        // The app closed after the snapshot: it comes back at the snapshot, done, waiting to go on.
        RestoreSteps again({home, state, dir.filePath("omarchy"), dir.filePath("skel")});
        QVERIFY(again.resume());
        QCOMPARE(again.step(), RestoreSteps::Snapshot);
        QVERIFY(again.outcome(RestoreSteps::Snapshot).ok);
        QCOMPARE(readFile(fake + "/log").count("omarchy-snapshot create"), 1);
        again.next();
        while (again.step() != RestoreSteps::Finish) {
            QVERIFY(runStep(again));
            QVERIFY2(again.outcome(again.step()).ok, qPrintable(again.outcome(again.step()).error));
            again.next();
        }
        QCOMPARE(readFile(home + "/Docs/letter.txt"), QByteArray("dear"));
        // Only what was chosen: no lists, so nothing was installed.
        QVERIFY(!readFile(fake + "/log").contains("omarchy-pkg-add"));
        qputenv("PATH", path);
    }

    void restoreStepsWarnOnAUsedComputerAndStopOnAnotherVersion() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        const QString home = dir.filePath("home/anna");
        put(home, "Documents/cv.pdf", "mine");
        const QString fake = fakeCommands(dir.path(), home);
        RestoreSteps steps({home, home + "/.local/state/omamove/restore", dir.filePath("omarchy"), dir.filePath("skel")});
        QString error;
        QVERIFY(steps.start(index, items, &error));
        QVERIFY(runStep(steps));
        // A computer in use is a warning: Next doesn't go past it, Restore anyway does, and the report keeps what was found.
        QCOMPARE(steps.outcome(RestoreSteps::Check).failed, QStringList({"Files in ~/Documents (1 files)"}));
        QVERIFY(steps.outcome(RestoreSteps::Check).inUse);
        steps.next();
        QCOMPARE(steps.step(), RestoreSteps::Check);

        QFile::remove(home + "/Documents/cv.pdf");
        write(fake + "/version", "5.0\n");
        QVERIFY(runStep(steps));
        QVERIFY(steps.outcome(RestoreSteps::Check).error.startsWith("This package was made on Omarchy 4.6.1, and can't be restored onto Omarchy 5.0."));
        // Another version can't be gone past; a computer in use can.
        steps.restoreAnyway();
        QCOMPARE(steps.step(), RestoreSteps::Check);
        write(fake + "/version", "4.6.1\n");
        put(home, "Documents/cv.pdf", "mine");
        QVERIFY(runStep(steps));
        steps.restoreAnyway();
        QCOMPARE(steps.step(), RestoreSteps::Snapshot);
        QVERIFY(steps.outcome(RestoreSteps::Check).ok);
        QVERIFY(steps.outcome(RestoreSteps::Check).notes.join('\n').contains("already in use (Files in ~/Documents (1 files))"));
        qputenv("PATH", path);
    }

    void ageLocksAKeyAndStreamsThroughIt() {
        QVERIFY2(Age::available(), "age is needed: omarchy-pkg-add age");
        QTemporaryDir dir;
        QString error;
        Age::Key key = Age::generate(&error);
        QVERIFY2(key.recipient.startsWith("age1"), qPrintable(error));

        // The password goes through age's terminal prompt, both times when locking.
        const QString keyFile = dir.filePath("p.omamove.key");
        QVERIFY2(Age::lock(key.identity, "correct horse ✓", keyFile, &error), qPrintable(error));
        QVERIFY(Age::isEncrypted(keyFile));
        QVERIFY(!readFile(keyFile).contains("AGE-SECRET-KEY"));
        bool wrong = false;
        QVERIFY(Age::unlock(keyFile, "battery staple", &error, &wrong).isEmpty());
        QVERIFY(wrong);
        QCOMPARE(Age::unlock(keyFile, "correct horse ✓", &error, &wrong), key.identity);

        // Wiping a copy someone else still holds only lets go of it, rather than cutting them off.
        QByteArray held = key.identity, copy = held;
        wipe(copy);
        QVERIFY(copy.isEmpty());
        QCOMPARE(held, key.identity);

        // A password a terminal would mangle is refused rather than locked in mangled.
        QVERIFY(!Age::typeable("two\nlines"));
        QVERIFY(!Age::typeable("tab\there"));
        QVERIFY(Age::typeable("correct horse ✓"));
        QVERIFY(!Age::lock(key.identity, "a\u0003b", dir.filePath("q.key"), &error));

        // Streams in and out, and a changed byte fails the whole read.
        QByteArray plain(3 << 20, Qt::Uninitialized);
        QRandomGenerator(3).fillRange(reinterpret_cast<quint32 *>(plain.data()), plain.size() / 4);
        QFile out(dir.filePath("part"));
        QVERIFY(out.open(QIODevice::WriteOnly));
        Age::Encrypter encrypter(key.recipient, [&](const QByteArray &bytes) { return out.write(bytes) == bytes.size(); });
        for (qsizetype at = 0; at < plain.size(); at += 1 << 20)
            QVERIFY(encrypter.write(plain.constData() + at, 1 << 20));
        QVERIFY(encrypter.finish());
        out.close();
        const auto decrypt = [&](const QString &path, qint64 *last) {
            Age::Decrypter decrypter(path, key.identity);
            QByteArray back, buffer(1 << 16, Qt::Uninitialized);
            for (qint64 n; (n = decrypter.read(buffer.data(), buffer.size())) > 0;)
                back.append(buffer.constData(), n);
            *last = decrypter.read(buffer.data(), buffer.size());
            return back;
        };
        qint64 last = 0;
        QCOMPARE(decrypt(out.fileName(), &last), plain);
        QCOMPARE(last, 0);
        QByteArray damaged = readFile(out.fileName());
        damaged[damaged.size() / 2] = char(damaged[damaged.size() / 2] ^ 1);
        write(dir.filePath("damaged"), damaged);
        decrypt(dir.filePath("damaged"), &last);
        QCOMPARE(last, -1);
    }

    void encryptedPackageRoundTrip() {
        QVERIFY2(Age::available(), "age is needed: omarchy-pkg-add age");
        QTemporaryDir dir;
        const QString old = dir.filePath("home/alex");
        QList<Scanner::Item> items = makePackHome(old);
        put(old, ".ssh/id_ed25519", "-----BEGIN OPENSSH PRIVATE KEY-----\nsecret\n");
        ::chmod(qPrintable(old + "/.ssh"), 0700);
        Scanner::Item ssh;
        ssh.id = "secrets.ssh";
        ssh.group = "secrets";
        ssh.travel = "secret";
        ssh.tree = ".ssh";
        items << ssh;
        PackageWriter::Options options = packOptions(old, dir.filePath("package"));
        options.header.insert("home", old);
        options.password = "open sesame";

        // Stopped after the first part, then carried on with no password: only the public key is kept.
        int calls = 0;
        options.progress = [&](qint64, qint64) { return ++calls < 30; };
        QCOMPARE(PackageWriter::pack(items, options).status, PackageWriter::Result::Cancelled);
        QVERIFY(QFileInfo::exists(dir.filePath("package/test-2026-12-12.omamove.key")));
        // The checkpoint lists every path: it stays in the home folder, for its owner only, never on the drive.
        QVERIFY(QDir(dir.filePath("package")).entryList({"*.progress", "*.files", "*.records"}, QDir::Files).isEmpty());
        const QString packing = old + "/.local/state/omamove/packing";
        const QStringList work = QDir(packing).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QCOMPARE(work.size(), 1);
        QVERIFY(readFile(packing + '/' + work[0] + "/files").contains(".ssh/id_ed25519"));
        QVERIFY(!readFile(packing + '/' + work[0] + "/progress").contains("AGE-SECRET-KEY"));
        QCOMPARE(QFile::permissions(packing + '/' + work[0]) & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
        QCOMPARE(QFile::permissions(old + "/.local/state/omamove") & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
        options.password.clear();
        options.progress = {};
        const PackageWriter::Result packed = PackageWriter::pack(items, options);
        QVERIFY2(packed.status == PackageWriter::Result::Done, qPrintable(packed.error));
        QVERIFY(packed.parts > 1);
        QVERIFY(!QFileInfo::exists(packing + '/' + work[0]));

        // Nothing readable without the password: not the parts, not the index.
        const QString index = dir.filePath("package/test-2026-12-12.omamove");
        for (const QString &file : QDir(dir.filePath("package")).entryList({"test-2026-12-12.omamove*"}))
            QVERIFY2(Age::isEncrypted(dir.filePath("package/" + file)), qPrintable(file));
        // The unlocked key goes to a private file with a name no one can guess ahead, never a fixed one in /dev/shm.
        QVERIFY(readFile(dir.filePath("package/README.txt")).contains("key=$(mktemp -p \"${XDG_RUNTIME_DIR:-/dev/shm}\")"));
        QVERIFY(!readFile(dir.filePath("package/README.txt")).contains("/dev/shm/omamove.key"));
        QVERIFY(PackageReader::open(index).locked());
        bool wrong = false;
        QVERIFY(!PackageReader::unlock(index, "open sesame!", &wrong).ok());
        QVERIFY(wrong);

        // With it, the package checks and restores, the secret included.
        const PackageReader::Package package = PackageReader::unlock(index, "open sesame", &wrong);
        QVERIFY2(package.ok(), qPrintable(package.error));
        QVERIFY(package.manifest.value("encrypted").toBool());
        QCOMPARE(PackageReader::verify(package), QString());
        Restore::Options restoreOptions;
        const QString home = freshHome(dir.path(), &restoreOptions);
        restoreOptions.items = {"personal:Docs", "secrets.ssh"};
        const Restore::Result result = Restore::restore(package, restoreOptions);
        QVERIFY2(result.status == Restore::Result::Done, qPrintable(result.error));
        QCOMPARE(readFile(home + "/.ssh/id_ed25519"), readFile(old + "/.ssh/id_ed25519"));
        const auto mode = [](const QString &path) {
            struct stat st {};
            return ::stat(qPrintable(path), &st) == 0 ? int(st.st_mode & 07777) : -1;
        };
        QCOMPARE(mode(home + "/.ssh"), 0700);

        // A package from before folders' permissions were recorded keeps its secrets' folders private,
        // and only those. One that claims odd permissions gets no special bits, and stays usable.
        const int usual = mode(home + "/Docs");
        for (const bool recorded : {false, true}) {
            PackageReader::Package changed = package;
            if (recorded)
                changed.manifest.insert("folders", QJsonObject{{".ssh", 07055}});
            else
                changed.manifest.remove("folders");
            restoreOptions.home = dir.filePath(recorded ? "home/odd" : "home/older");
            restoreOptions.journal = restoreOptions.home + "-journal";
            QDir().mkpath(restoreOptions.home);
            QCOMPARE(Restore::restore(changed, restoreOptions).status, Restore::Result::Done);
            QCOMPARE(mode(restoreOptions.home + "/.ssh"), recorded ? 0755 : 0700);
            QCOMPARE(mode(restoreOptions.home + "/Docs"), usual);
        }
        QCOMPARE(readFile(home + "/Docs/big video.mp4"), readFile(old + "/Docs/big video.mp4"));

        // A changed byte in a part is caught when it's read.
        const QString part = dir.filePath("package/test-2026-12-12.omamove.001");
        QByteArray bytes = readFile(part);
        bytes[bytes.size() - 100] = char(bytes[bytes.size() - 100] ^ 1);
        write(part, bytes);
        QVERIFY(!PackageReader::verify(package).isEmpty());
        QString error;
        QVERIFY(!PackageReader::forEachMember(package, [](const QJsonObject &) { return true; },
                                              [](const QJsonObject &, const PackageReader::Read &read) {
                                                  QByteArray buffer(1 << 16, Qt::Uninitialized);
                                                  for (qint64 n; (n = read(buffer.data(), buffer.size())) > 0;) {}
                                                  return true;
                                              }, &error));
    }

    void usedSignsSpotAHomeInUse() {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("Work/tries"));
        QDir().mkpath(dir.filePath("Documents"));
        QCOMPARE(Restore::usedSigns(dir.path(), {"omamove", "age"}), QStringList());
        put(dir.path(), "Documents/cv.pdf", "x");
        put(dir.path(), ".claude/projects/p/s.jsonl", "{}");
        put(dir.path(), ".config/chromium/Default/History", QByteArray(2 << 20, 'h'));
        QCOMPARE(Restore::usedSigns(dir.path(), {"steam"}),
                 QStringList({"Files in ~/Documents (1 files)", "Claude Code history", "Browser data in ~/.config/chromium",
                              "1 packages installed beyond Omarchy's own"}));
        // Omamove itself and the package being opened are expected on the new computer, wherever they are.
        put(dir.path(), "Downloads/omamove", "binary");
        put(dir.path(), "Downloads/omarchy-2026.omamove", "index");
        put(dir.path(), "Downloads/omarchy-2026.omamove.001", "part");
        QVERIFY(!Restore::usedSigns(dir.path(), {}, false, {dir.filePath("Downloads/omamove"), dir.filePath("Downloads/omarchy-2026.omamove")})
                     .join('\n').contains("Downloads"));
        put(dir.path(), "Downloads/screenshot.png", "png");
        QVERIFY(Restore::usedSigns(dir.path(), {}, false, {dir.filePath("Downloads/omamove"), dir.filePath("Downloads/omarchy-2026.omamove")})
                    .contains("Files in ~/Downloads (1 files)"));
        QDir(dir.filePath("Downloads")).removeRecursively();

        // In Omarchy Sandbox, its shared folder and the packages it borrows don't count; the rest still does.
        put(dir.path(), "Sandbox/package.omamove", "x");
        QCOMPARE(Restore::usedSigns(dir.path(), {"steam"}, true),
                 QStringList({"Files in ~/Documents (1 files)", "Claude Code history", "Browser data in ~/.config/chromium"}));
        QVERIFY(Restore::usedSigns(dir.path(), {}).contains("Files in ~/Sandbox (1 files)"));
        QVERIFY(write(dir.filePath("cmdline"), "console=ttyS0 quiet rw sbuser=anna sbdisk=1\n"));
        QVERIFY(Restore::inSandbox(dir.filePath("cmdline")));
        QVERIFY(write(dir.filePath("cmdline"), "BOOT_IMAGE=/vmlinuz root=/dev/mapper/root rw\n"));
        QVERIFY(!Restore::inSandbox(dir.filePath("cmdline")));
        QVERIFY(!Restore::inSandbox(dir.filePath("missing")));
    }

    void tokensAreFoundByWhatTheyLookLike() {
        const QString a40(40, 'a');
        const auto kind = [](const QString &line, bool guide = false) { return Tokens::find(line.toUtf8(), guide).kind; };
        // Put together here, so no line of this file looks like a real one.
        const QMap<QString, QString> held{
            {"export GITHUB_TOKEN=gh" "p_" + a40.mid(4) + "1234", "GitHub token"},
            {"-----BEGIN OPENSSH PRIVATE " "KEY-----", "private key"},
            {"key = sk" "-ant-api03-" + a40 + "7", "API key"},
            {"url = https://me:hunter" "22@example.org/r.git", "password in a web address"},
            {"\"apiKey\": \"9f8e7d6c" "5b4a39281706\"", "token or key"},
            {"api_token: abc123" "def456ghi", "token or key"},
            {"password = \"correct" "horse\"", "password"},
            {"export DB_PASSWORD=correct" "horse", "password"},
        };
        for (auto it = held.begin(); it != held.end(); ++it)
            QVERIFY2(kind(it.key()) == it.value(), qPrintable(it.key() + " -> " + kind(it.key())));
        // Where a secret is kept, a stand-in for one, or a word that only looks like one.
        for (const QString &line : {QString("export GITHUB_TOKEN=$(pass show github)"), QString("token = $GITHUB_TOKEN_2026_LONG"),
                                    QString("api_key: YOUR_API_KEY_123"), QString("api_key = your-api-key-123456"), QString("--password-store=gnome-libsecret"),
                                    QString("max_tokens = 1234567890123"), QString("\"voice\": \"sk-SK-Chirp3-HD-Achernar\""), QString("password: required"),
                                    QString("password = \"$DB_PASS\""), QString("https://example.com:8080/@me"), QString("tokenizer = bert-base-uncased-2024")})
            QVERIFY2(kind(line).isEmpty(), qPrintable(line + " -> " + kind(line)));
        // A guide's "password = ..." is an example; a token in a known format isn't.
        QVERIFY(kind("password = \"correct" "horse\"", true).isEmpty());
        QCOMPARE(kind("gh" "p_" + a40.mid(4) + "1234", true), QString("GitHub token"));
        QCOMPARE(Tokens::find("a\nb\nexport DB_PASSWORD=correct" "horse\n").line, 3);
        QTemporaryDir dir;
        QVERIFY(put(dir.path(), "binary", QByteArray("\0DB_PASSWORD=correct" "horse\n", 27)));
        QCOMPARE(Tokens::findIn(dir.filePath("binary")).line, 0);
    }

    // A settings file with a token only goes into an encrypted package, and the rest of its row goes either way.
    void filesWithTokensNeedEncryption() {
        QTemporaryDir dir;
        const QString home = dir.filePath("home"), omarchy = dir.filePath("omarchy");
        const QByteArray secret = "export DB_PASSWORD=correct" "horse\n";
        put(home, ".bashrc", "alias g=git\n" + secret);
        put(home, ".config/starship.toml", "format = 1\n");
        put(home, ".config/hypr/extra.lua", "-- " + secret);
        put(home, ".config/thing/conf", secret);
        put(home, ".config/thing/extensions/code.js", secret);  // downloaded code isn't the user's
        put(home, ".claude/projects/x/s.jsonl", secret);        // nor are conversations read
        put(home, "Docs/notes.txt", secret);                    // or personal files
        PackModel model;
        const QJsonObject catalogue = Scanner::loadCatalogue();
        model.setContents(Scanner::scan(catalogue, home, omarchy + "/config"), catalogue, {}, {}, home);
        const auto packed = [&] {
            QStringList files;
            for (const Scanner::Item &item : model.selectedItems())
                Scanner::forEachFile(home, item, [&](const QString &rel) { files << rel; });
            files.sort();
            return files;
        };
        const auto rowOf = [&](const QString &label) {
            for (int row = 0; row < model.rowCount(); ++row)
                if (model.data(model.index(row), PackModel::LabelRole).toString() == label)
                    return row;
            return -1;
        };
        const auto get = [&](const QString &label, int role) { return model.data(model.index(rowOf(label)), role); };
        model.toggle(rowOf(".config/thing"));
        QCOMPARE(packed(), QStringList({".claude/projects/x/s.jsonl", ".config/starship.toml", ".config/thing/extensions/code.js", "Docs/notes.txt"}));
        QCOMPARE(model.heldBackCount(), 3);
        QCOMPARE(get("Shell, starship, git, tmux", PackModel::DetailRole).toString(), QString("1 files need encryption"));
        QCOMPARE(model.preview(rowOf("Shell, starship, git, tmux")), QString("Only an encrypted package can hold these:\n~/.bashrc, line 2: password"));
        // A row with nothing else in it is locked, and ticks itself once the package is encrypted.
        QVERIFY(get("hypr/extra.lua", PackModel::LockedRole).toBool());
        QCOMPARE(get("hypr/extra.lua", PackModel::DetailRole).toString(), QString("added by you, needs encryption: password"));
        const qint64 without = model.selectedSize();
        model.setEncrypted(true);
        QCOMPARE(packed(), QStringList({".bashrc", ".claude/projects/x/s.jsonl", ".config/hypr/extra.lua", ".config/starship.toml", ".config/thing/conf",
                                        ".config/thing/extensions/code.js", "Docs/notes.txt"}));
        QCOMPARE(model.heldBackCount(), 0);
        QVERIFY(model.selectedSize() > without);
        model.setEncrypted(false);
        QVERIFY(!packed().contains(".bashrc") && !packed().contains(".config/hypr/extra.lua"));
        QCOMPARE(model.selectedSize(), without);
    }

    // The user's changes to a git plugin come back over the version they were made on, and Undo takes them out.
    void pluginChangesComeBack() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        qputenv("GIT_CONFIG_GLOBAL", "/dev/null");
        const auto git = [](const QString &folder, const QStringList &arguments) {
            QProcess process;
            process.start("git", QStringList{"-C", folder, "-c", "user.name=t", "-c", "user.email=t@example.com", "-c", "init.defaultBranch=main"} + arguments);
            process.waitForFinished();
            return process.exitCode() == 0 ? QString::fromUtf8(process.readAllStandardOutput()).trimmed() : QString("failed");
        };
        const QString old = dir.filePath("home/alex"), plugins = ".config/omarchy/plugins/";
        const QString upstream = dir.filePath("fake/repos/weather.git"), mine = old + '/' + plugins + "weather";
        put(upstream, "manifest.json", R"({"id":"acme.weather"})");
        put(upstream, "Main.qml", "one\n");
        put(upstream, "Other.qml", "one\n");
        git(upstream, {"init", "-q"});
        git(upstream, {"add", "."});
        git(upstream, {"commit", "-qm", "one"});
        const QString first = git(upstream, {"rev-parse", "HEAD"});
        QDir().mkpath(old + '/' + plugins);
        QCOMPARE(git(dir.path(), {"clone", "-q", upstream, mine}), QString());
        git(mine, {"remote", "set-url", "origin", "https://example.com/weather.git"});
        QVERIFY(SystemFacts::sources(old, ".config/omarchy/plugins").value(0).changed.isEmpty());
        // A commit of the user's own, and a file never committed.
        put(mine, "Main.qml", "mine\n");
        git(mine, {"commit", "-qam", "mine"});
        put(mine, "Extra ü.qml", "extra\n");
        // Meanwhile the plugin itself moves on, in the same file and another.
        put(upstream, "Main.qml", "two\n");
        put(upstream, "Other.qml", "two\n");
        git(upstream, {"commit", "-qam", "two"});

        SystemFacts::Lists lists;
        lists.plugins = SystemFacts::sources(old, ".config/omarchy/plugins");
        QCOMPARE(lists.plugins.value(0).changed, QStringList({"Extra ü.qml", "Main.qml"}));
        QCOMPARE(lists.plugins.value(0).commit, first);
        PackModel model;
        model.setContents({}, Scanner::loadCatalogue(), lists, {}, old);
        PackageWriter::Options options = packOptions(old, dir.filePath("package"));
        options.header = {{"home", old}, {"omarchyVersion", "4.6.1"}};
        options.report = model.report();
        QCOMPARE(PackageWriter::pack(model.selectedItems(), options).status, PackageWriter::Result::Done);

        const auto restoreInto = [&](const QString &name, const std::function<void(RestoreSteps &, const QString &)> &check) {
            const QString home = dir.filePath("home/" + name);
            QDir().mkpath(home);
            fakeCommands(dir.path(), home);
            write(dir.filePath("bin/omarchy-plugin-add"), QString("#!/bin/bash\ngit clone -q '%1' '%2/%3weather'\n").arg(upstream, home, plugins).toUtf8());
            RestoreSteps steps({home, home + "/.local/state/omamove/restore", dir.filePath("omarchy"), dir.filePath("skel")});
            QString error;
            QVERIFY2(steps.start(dir.filePath("package/test-2026-12-12.omamove"), {"reinstall.plugins", "plugin:weather", "changes.plugins.weather"}, &error), qPrintable(error));
            while (steps.step() != RestoreSteps::PluginsThemes) {
                QVERIFY(runStep(steps));
                steps.next();
            }
            QVERIFY(runStep(steps));
            check(steps, home + '/' + plugins + "weather/");
        };
        restoreInto("anna", [&](RestoreSteps &steps, const QString &folder) {
            QCOMPARE(readFile(folder + "Main.qml"), QByteArray("mine\n"));
            QCOMPARE(readFile(folder + "Extra ü.qml"), QByteArray("extra\n"));
            QCOMPARE(readFile(folder + "Other.qml"), QByteArray("one\n"));
            QCOMPARE(steps.outcome(RestoreSteps::PluginsThemes).notes, QStringList({"weather is at the version you changed, not its newest one."}));
            steps.undoAll();
            QCOMPARE(readFile(folder + "Main.qml"), QByteArray("one\n"));
            QVERIFY(!QFileInfo::exists(folder + "Extra ü.qml"));
        });
        // The version they were made on is gone from the repository: the plugin comes as it is, and that's said.
        QDir(upstream + "/.git").removeRecursively();
        git(upstream, {"init", "-q"});
        git(upstream, {"add", "."});
        git(upstream, {"commit", "-qm", "new start"});
        restoreInto("bert", [&](RestoreSteps &steps, const QString &folder) {
            QCOMPARE(readFile(folder + "Main.qml"), QByteArray("two\n"));
            QVERIFY(!QFileInfo::exists(folder + "Extra ü.qml"));
            QVERIFY(steps.outcome(RestoreSteps::PluginsThemes).notes.value(0).startsWith("Your changes to weather weren't used"));
        });
        qunsetenv("GIT_CONFIG_GLOBAL");
        qputenv("PATH", path);
    }

    // What the settings step says it will do is what it then does.
    void changesAreWhatTheRestoreDoes() {
        QTemporaryDir dir;
        QStringList ids;
        const PackageReader::Package package = PackageReader::open(packOldHome(dir.path(), &ids));
        Restore::Options options;
        const QString home = freshHome(dir.path(), &options);
        options.items = {"apps.app", "agents.claude"};
        const QMap<QString, QString> before = snapshot(home);
        const QHash<QString, Restore::Changes> said = Restore::changes(package, options);
        QCOMPARE(snapshot(home), before);
        QCOMPARE(said.value("apps.app").replaced, QStringList({".config/app/settings.conf"}));
        QCOMPARE(said.value("apps.app").kept, QStringList({".config/app/keep.conf"}));
        QStringList added = said.value("apps.app").added;
        added.sort();
        QCOMPARE(added, QStringList({".config/app/current", ".config/app/icon.bin"}));
        QCOMPARE(said.value("agents.claude").added.size(), 1);
        const Restore::Result result = Restore::restore(package, options);
        QCOMPARE(result.status, Restore::Result::Done);
        QCOMPARE(result.written, 4);
        QCOMPARE(result.skipped.size(), 1);
        for (const QString &rel : said.value("agents.claude").added + said.value("apps.app").added)
            QVERIFY2(QFileInfo::exists(home + '/' + rel), qPrintable(rel));
        // A link that already points there is left alone, even where Omarchy has one of its own.
        put(dir.path(), "omarchy/config/app/current", "x");
        options.journal = dir.filePath("journal2");
        QVERIFY(Restore::changes(package, options).value("apps.app").kept.contains(".config/app/current"));
        QCOMPARE(Restore::changes(package, options).value("apps.app").replaced, QStringList({".config/app/settings.conf"}));
        QCOMPARE(Restore::restore(package, options).written, 1);
    }

    void diagnosticLogIsPrivate() {
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir data;
        qputenv("XDG_DATA_HOME", data.path().toUtf8());
        DiagnosticLog::initialize();
        QVERIFY(!DiagnosticLog::path().isEmpty());
        DiagnosticLog::info("packed 3 items");
        QFile log(DiagnosticLog::path());
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY(log.readAll().contains("[INFO] packed 3 items"));
        QCOMPARE(log.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
    }

    void baseSizeIgnoresOtherSections() {
        QTemporaryDir dir;
        const QString path = dir.filePath("shell.toml");
        QVERIFY(write(path, "[font-extra]\nbase-size = 20\n"));
        QCOMPARE(Theme::readBaseSize(path), 0);
        QCOMPARE(Theme::readBaseSize(dir.filePath("missing.toml")), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeDimsTextOnlyAsFarAsItReads() {
        const auto luminance = [](const QColor &c) {
            const auto linear = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
            return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
        };
        // Rosé Pine Dawn, Catppuccin Latte, Everforest, Tokyo Night and Gruvbox, where a fixed share fell short.
        const QList<std::tuple<QString, QString, QString>> themes{
            {"light", "#faf4ed", "#575279"}, {"light", "#eff1f5", "#4c4f69"}, {"dark", "#2d353b", "#d3c6aa"},
            {"dark", "#1a1b26", "#a9b1d6"}, {"dark", "#282828", "#d4be98"}};
        for (const auto &[mode, background, foreground] : themes) {
            QTemporaryDir dir;
            QVERIFY(QDir(dir.path()).mkpath("theme"));
            QVERIFY(write(dir.path() + "/theme/colors.toml",
                          QString("mode = \"%1\"\nbackground = \"%2\"\nforeground = \"%3\"\n").arg(mode, background, foreground).toUtf8()));
            Theme theme(dir.path());
            const double a = luminance(theme.dim()), b = luminance(theme.background());
            const double contrast = (std::max(a, b) + .05) / (std::min(a, b) + .05);
            QVERIFY2(contrast >= 4.5, qPrintable(background + ": " + QString::number(contrast)));
            QVERIFY(theme.dim() != theme.foreground());  // still quieter than the text
        }
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        QMap<QString, bool> used = translatables(sources, &problems);
        // The catalogue's labels are shown translated too.
        const QJsonObject catalogue = Scanner::loadCatalogue(sources + "/catalogue.json");
        for (const QJsonValue &group : catalogue.value("groups").toArray())
            used.insert(group.toObject().value("label").toString(), false);
        for (const QJsonValue &entry : catalogue.value("entries").toArray())
            for (const char *key : {"label", "app", "hint"})
                if (const QString text = entry.toObject().value(key).toString(); !text.isEmpty())
                    used.insert(text, false);
        for (const QJsonValue &name : catalogue.value("fileNames").toObject())
            used.insert(name.toString(), false);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void restoreWindowWalksTheSteps() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items);
        QVERIFY(!index.isEmpty());
        const QString home = dir.filePath("home/anna");
        QDir().mkpath(home);
        const QString fake = fakeCommands(dir.path(), home);
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, home, dir.filePath("omarchy"));
        RestoreFlow restore(nullptr, home, dir.filePath("omarchy"), dir.filePath("skel"));

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("packModel", backend.model());
        engine.rootContext()->setContextProperty("restore", &restore);
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Opening checks the package at once, and shows the move to another home.
        restore.openPath(index);
        QVERIFY(restore.active());
        const auto finished = [&] { return restore.outcomes().value(restore.step()).toMap().value("finished").toBool(); };
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QCOMPARE(item(window->contentItem(), "stepHeading")->property("text").toString(), QString("Check the package"));
        QTRY_VERIFY(item(window->contentItem(), "rewritePreview")->isVisible());
        shot(window, "r1-check");
        QCOMPARE(restore.preview().value("rewritten").toStringList(), QStringList({".config/app/paths.conf"}));

        // Enter goes on to the snapshot, which asks for the password first.
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(restore.step(), int(RestoreSteps::Snapshot));
        QTRY_VERIFY(item(window->contentItem(), "sudoPassword")->hasActiveFocus());
        shot(window, "r2-password");
        for (const char c : QByteArray("nope"))
            QTest::keyClick(window, c);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(item(window->contentItem(), "sudoError")->isVisible());
        QVERIFY(!restore.running());
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        for (const char c : QByteArray("secret"))
            QTest::keyClick(window, c);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QTRY_VERIFY(item(window->contentItem(), "snapshotDone")->isVisible());
        // What the snapshot command printed is there under Show details.
        QTRY_VERIFY(item(window->contentItem(), "detailsButton")->isVisible());
        shot(window, "r2-done");
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(restore.step(), int(RestoreSteps::Apps));

        shot(window, "r3-apps");
        // The apps' checklist: each app by its launcher name, then web apps, then each source's
        // command-line tools under one row.
        const auto rowIds = [&] {
            QStringList ids;
            for (const QVariant &row : restore.checklist())
                ids << row.toMap().value("id").toString();
            return ids;
        };
        // git is on this computer already, so it's under the last row, closed and not ticked.
        QCOMPARE(rowIds(), QStringList({"app:org.example.App", "app:steam", "webapp:HEY", "tools:repo", "app:ghost", "app:htop",
                                        "tools:aur", "app:yay-thing", "here:2", "app:git"}));
        QVERIFY(!restore.items().contains("app:git"));
        QCOMPARE(restore.checklist().value(1).toMap().value("label").toString(), QString("Steam"));
        auto *checklist = window->findChild<QObject *>("checklist");
        QCOMPARE(checklist->property("count").toInt(), 6);  // the tools wait inside their closed rows
        // Space unticks Steam; on the tools row it unticks every tool, and Right shows them.
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Space);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(!restore.items().contains("app:steam"));
        QVERIFY(!restore.items().contains("app:ghost") && !restore.items().contains("app:htop"));
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_COMPARE(checklist->property("count").toInt(), 8);
        // What's here already opens to show each, with nothing to tick and no tags; Space does nothing.
        for (int i = 0; i < 4; ++i)
            QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_COMPARE(checklist->property("count").toInt(), 9);
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(!restore.items().contains("app:git"));
        {
            QQuickItem *git = nullptr;
            QMetaObject::invokeMethod(checklist, "itemAt", Q_RETURN_ARG(QQuickItem *, git), Q_ARG(int, 8));
            QVERIFY(git);
            for (QQuickItem *child : git->findChildren<QQuickItem *>())
                if (child->property("kind").toString() == QLatin1String("hardware"))
                    QVERIFY(!child->isVisible());
        }
        shot(window, "r3-apps-here");
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_COMPARE(checklist->property("count").toInt(), 8);
        for (int i = 0; i < 4; ++i)
            QTest::keyClick(window, Qt::Key_Up);
        // In a short window, ticking a row far down leaves the list where it was.
        {
            const QSize tall = window->size();
            window->resize(tall.width(), 330);
            for (int i = 0; i < 3; ++i)
                QTest::keyClick(window, Qt::Key_Down);
            auto *flick = item(window->contentItem(), "restoreScroll")->property("contentItem").value<QQuickItem *>();
            QTRY_VERIFY(flick->property("contentY").toReal() > 0);
            QTest::qWait(100);
            // Scrolled to the end, a click on a row in view ticks it, and the list stays put.
            flick->setProperty("contentY", flick->property("contentHeight").toReal() - flick->height());
            QTest::qWait(100);
            const qreal y = flick->property("contentY").toReal();
            QQuickItem *htop = nullptr;
            QMetaObject::invokeMethod(checklist, "itemAt", Q_RETURN_ARG(QQuickItem *, htop), Q_ARG(int, 5));
            QTest::mouseClick(window, Qt::LeftButton, {}, htop->mapToScene(QPointF(htop->width() / 2, htop->height() / 2)).toPoint());
            QVERIFY(restore.items().contains("app:htop"));
            QTest::qWait(100);
            QCOMPARE(flick->property("contentY").toReal(), y);
            restore.setTicked("app:htop", false);
            window->resize(tall);
            // V says what the selected row is, from what the package wrote down, and V again closes it.
            for (int i = 0; i < 4; ++i)
                QTest::keyClick(window, Qt::Key_Up);
            auto *tip = item(window->contentItem(), "rowTip");
            QVERIFY(!tip->isVisible());
            QTest::keyClick(window, Qt::Key_V);
            QTRY_VERIFY(tip->isVisible());
            QCOMPARE(tip->childItems().value(0)->property("text").toString(), QString("A store and launcher for games"));
            shot(window, "r3-apps-tip");
            QTest::keyClick(window, Qt::Key_V);
            QTRY_VERIFY(!tip->isVisible());
            QTest::keyClick(window, Qt::Key_Down);
            QTest::keyClick(window, Qt::Key_Down);
        }
        // One tool ticked again leaves its row half-ticked.
        restore.setTicked("app:ghost", true);
        QVERIFY(restore.checklist().value(3).toMap().value("partial").toBool());
        QCOMPARE(item(window->contentItem(), "sudoPassword")->property("text").toString(), QString());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        // The list follows the keyboard: in a short window, Down to the last row scrolls it into view.
        const QSize size = window->size();
        window->resize(size.width(), 330);
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(window, Qt::Key_Down);
        QQuickItem *last = nullptr;
        QMetaObject::invokeMethod(checklist, "itemAt", Q_RETURN_ARG(QQuickItem *, last), Q_ARG(int, 6));
        QVERIFY(last);
        QTRY_VERIFY(last->mapToScene(QPointF(0, last->height())).y() <= window->height());
        window->resize(size);
        QTest::keyClick(window, Qt::Key_Up);
        QTest::keyClick(window, Qt::Key_Up);
        QTest::keyClick(window, Qt::Key_Up);
        shot(window, "r3-apps-result");
        // Only what stayed ticked is installed.
        QVERIFY(!readFile(fake + "/log").contains("omarchy-pkg-add"));
        QVERIFY(readFile(fake + "/log").contains("omarchy-pkg-aur-add yay-thing"));
        // Each ticked row says whether it arrived: ghost isn't in the repositories, so its tools row is marked too.
        QCOMPARE(restore.outcomes().value(RestoreSteps::Apps).toMap().value("missingIds").toStringList(), QStringList{"app:ghost"});
        // A package that is neither an app nor a command isn't a row and isn't installed, only listed.
        QVERIFY(restore.outcomes().value(RestoreSteps::Apps).toMap().value("notes").toStringList().join('\n').contains("linux-firmware"));
        QVERIFY(!readFile(fake + "/log").contains("linux-firmware"));
        // What's on screen, as text.
        const auto texts = [&] {
            QStringList all;
            QList<QQuickItem *> walk{window->contentItem()};
            while (!walk.isEmpty()) {
                QQuickItem *at = walk.takeFirst();
                if (!at->isVisible())
                    continue;
                if (at->property("text").isValid())
                    all << at->property("text").toString();
                walk += at->childItems();
            }
            return all;
        };
        // R tries again only what's missing: ghost is in the repositories by now.
        QVERIFY(item(window->contentItem(), "retryButton")->isVisible());
        write(fake + "/available", "base\ngit\nsteam\nghost\nhtop\n");
        write(fake + "/log", "");
        QTest::keyClick(window, Qt::Key_R);
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QVERIFY(restore.outcomes().value(RestoreSteps::Apps).toMap().value("missingIds").toStringList().isEmpty());
        QVERIFY(readFile(fake + "/log").contains("omarchy-pkg-add ghost"));
        QVERIFY(!readFile(fake + "/log").contains("omarchy-pkg-aur-add"));
        QVERIFY(!item(window->contentItem(), "retryButton")->isVisible());
        QTest::keyClick(window, Qt::Key_Return);

        QCOMPARE(restore.step(), int(RestoreSteps::PluginsThemes));
        // The Apps step's output isn't shown as this step's.
        QCOMPARE(restore.log(), QString());
        // A plugin made by hand waits for its tick like one from git; a theme has no code to wait for.
        QVERIFY(!restore.items().contains("handmade.plugins.pet") && restore.items().contains("handmade.themes.mine"));
        QVERIFY(texts().contains("plugin made by hand") && texts().contains("theme made by hand"));
        restore.setTicked("handmade.plugins.pet", true);
        shot(window, "r3-plugins");
        QTest::keyClick(window, Qt::Key_Return);  // plugins and themes
        // The plugin made by hand goes back on too; the widget it followed isn't on this bar, so it goes at the end.
        QTRY_VERIFY_WITH_TIMEOUT(readFile(fake + "/log").contains("omarchy-plugin-enable acme.pet --section left --after gone\n"
                                                                  "omarchy-plugin-enable acme.pet --section left\n"), 30000);
        // The web app the Apps step just added is here now, but it stays among what was restored.
        QVERIFY(restore.items().contains("webapp:HEY"));
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QTest::keyClick(window, Qt::Key_Return);

        // Settings: the monitors were made for the old computer, so they start unticked.
        QCOMPARE(restore.step(), int(RestoreSteps::Settings));
        // What will change is said first, and follows the ticks; F lists the files.
        auto *willChange = item(window->contentItem(), "willChange");
        QTRY_VERIFY(willChange->isVisible());
        const QStringList adds = restore.changes().value("added").toStringList();
        QCOMPARE(adds, QStringList({"~/.config/app/paths.conf", "~/.config/app/settings.conf", "~/.local/state/omarchy/settings/font"}));
        auto *willChangeText = item(window->contentItem(), "willChangeText");
        QCOMPARE(willChangeText->property("text").toString(), QString("3 files are added. The theme becomes mine."));
        QTest::keyClick(window, Qt::Key_F);
        QVERIFY(willChange->property("open").toBool());
        shot(window, "r5-settings");
        QTest::keyClick(window, Qt::Key_F);
        restore.setTicked("omarchy.state", false);
        QTRY_COMPARE(willChangeText->property("text").toString(), QString("2 files are added."));
        restore.setTicked("omarchy.state", true);
        bool monitorsTicked = true;
        for (const QVariant &row : restore.checklist())
            if (row.toMap().value("id") == "omarchy.monitors")
                monitorsTicked = row.toMap().value("ticked").toBool();
        QVERIFY(!monitorsTicked);
        // A settings row's tip lists the files it writes.
        for (const QVariant &row : restore.checklist())
            if (row.toMap().value("id") == "omarchy.state")
                QVERIFY2(row.toMap().value("about").toString() == "Writes:\n~/.local/state/omarchy/settings/font", qPrintable(row.toMap().value("about").toString()));
        // Ticking a file ticks the ones it needs; unticking it leaves them.
        restore.setTicked("omarchy.state", false);
        restore.setTicked("omarchy.monitors", true);
        QVERIFY(restore.items().contains("omarchy.state"));
        restore.setTicked("omarchy.monitors", false);
        QVERIFY(restore.items().contains("omarchy.state") && !restore.items().contains("omarchy.monitors"));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QVERIFY(!QFileInfo::exists(home + "/.config/hypr/monitors.lua"));
        // Each ticked row was called done as its files were, and the unticked one wasn't.
        QTRY_VERIFY(!restore.doneItems().isEmpty());
        for (const QVariant &row : restore.checklist())
            QCOMPARE(restore.doneItems().contains(row.toMap().value("id").toString()), row.toMap().value("ticked").toBool());
        QTest::keyClick(window, Qt::Key_Return);

        QVERIFY(restore.checklist().value(0).toMap().value("size").toLongLong() > 700 * 1024);
        // With nothing ticked the button says it goes on, and does.
        auto *primary = item(window->contentItem(), "primaryButton");
        QCOMPARE(primary->property("text").toString(), QString("Copy files"));
        restore.setTicked("personal:Docs", false);
        QTRY_COMPARE(primary->property("text").toString(), QString("Next: Secrets"));
        restore.setTicked("personal:Docs", true);
        QTRY_COMPARE(primary->property("text").toString(), QString("Copy files"));
        shot(window, "r5-personal");
        put(home, "Docs/run.sh", "mine\n");
        QTest::keyClick(window, Qt::Key_Return);  // personal files
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QCOMPARE(readFile(home + "/Docs/letter.txt"), QByteArray("dear"));
        QTest::keyClick(window, Qt::Key_Return);
        // Secrets has nothing to choose, so it runs by itself.
        QCOMPARE(restore.step(), int(RestoreSteps::Secrets));
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(restore.step(), int(RestoreSteps::Finish));
        QCOMPARE(item(window->contentItem(), "stepHeading")->property("text").toString(), QString("Your new install is ready"));
        shot(window, "r8-finish");
        // The theme from git, the theme made by hand and the plugin that was ticked.
        QVERIFY2(texts().contains("3 added"), qPrintable(texts().join('\n')));
        // A file that was here already was kept; a link leading outside was left out.
        QVERIFY2(texts().contains("45 files written; 1 already here and kept; 1 left out"), qPrintable(texts().join('\n')));
        // Enter asks before logging out, and Enter again stays: the keyboard starts on that answer.
        auto *logOut = window->findChild<QObject *>("logOutQuestion");
        for (const int key : {Qt::Key_Return, Qt::Key_Escape}) {
            QTest::keyClick(window, Qt::Key_Return);
            QTRY_VERIFY(logOut->property("opened").toBool());
            shot(window, "r8-log-out");
            QTest::keyClick(window, Qt::Key(key));
            QTRY_VERIFY(!logOut->property("visible").toBool());
        }
        QVERIFY(!readFile(fake + "/log").contains("omarchy-system"));
        // The full report lists every step and how it went.
        const QByteArray report = readFile(restore.writeReport());
        QVERIFY2(report.contains("6. Personal files: done"), report.constData());
        QVERIFY(report.contains("3. Apps: done"));
        // Seen from the start screen, the finished restore is the last one, still undoable.
        {
            RestoreFlow start(nullptr, home, dir.filePath("omarchy"), dir.filePath("skel"));
            QVERIFY(start.lastRestore().value("finished").toBool());
            QCOMPARE(start.lastRestore().value("name").toString(), QString("test-2026-12-12"));
        }

        // U asks to undo; Escape keeps everything.
        auto *question = window->findChild<QObject *>("undoQuestion");
        QTest::keyClick(window, Qt::Key_U);
        QTRY_VERIFY(question->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!question->property("visible").toBool());
        QVERIFY(QFileInfo::exists(home + "/Docs/letter.txt"));
        QMetaObject::invokeMethod(question, "accept");
        QTRY_VERIFY_WITH_TIMEOUT(restore.undone().contains("putBack"), 30000);
        // Undo leaves only the file that was the user's own.
        QCOMPARE(QDir(home + "/Docs").entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), QStringList("run.sh"));
        QCOMPARE(readFile(home + "/Docs/run.sh"), QByteArray("mine\n"));
        QTest::keyClick(window, Qt::Key_Return);  // Done
        QVERIFY(!restore.active());
        QVERIFY(!restore.canResume());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
        qputenv("PATH", path);
    }

    void restoreWindowAsksForThePassword() {
        QTemporaryDir dir;
        const QByteArray path = qgetenv("PATH");
        QStringList items;
        const QString index = packForSteps(dir.path(), &items, "open sesame");
        QVERIFY(!index.isEmpty());
        const QString home = dir.filePath("home/anna");
        QDir().mkpath(home);
        put(home, ".local/share/keyrings/Default_keyring.keyring", "new empty keyring\n");
        put(home, ".config/mimeapps.list", "[Default Applications]\ntext/html=chromium.desktop\n");
        const QString fake = fakeCommands(dir.path(), home);
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, home, dir.filePath("omarchy"));
        auto restore = std::make_unique<RestoreFlow>(nullptr, home, dir.filePath("omarchy"), dir.filePath("skel"));

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("packModel", backend.model());
        engine.rootContext()->setContextProperty("restore", restore.get());
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // A screenshot taken on the new computer before restoring.
        put(home, "Pictures/Screenshots/shot.png", "png");
        // Opening asks for the password first; a wrong one says so and lets you try again.
        restore->openPath(index);
        QVERIFY(restore->needsPassword());
        QTRY_VERIFY(item(window->contentItem(), "passwordPanel")->isVisible());
        QTRY_VERIFY(item(window->contentItem(), "restorePassword")->hasActiveFocus());
        for (const char c : QByteArray("open sesam"))
            QTest::keyClick(window, c);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!restore->passwordError().isEmpty(), 30000);
        QVERIFY(restore->needsPassword());
        QTest::keyClick(window, Qt::Key_E);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!restore->needsPassword(), 30000);

        // Then the check runs, and the Secrets step has the secret to tick.
        const auto finished = [&] { return restore->outcomes().value(restore->step()).toMap().value("finished").toBool(); };
        QTRY_VERIFY_WITH_TIMEOUT(finished(), 30000);
        QVERIFY(restore->packageFacts().value("encrypted").toBool());
        // The screenshot makes this a computer in use: a warning, and G restores anyway.
        QVERIFY(restore->outcomes().value(0).toMap().value("inUse").toBool());
        QTRY_VERIFY(item(window->contentItem(), "restoreAnywayButton")->isVisible());
        shot(window, "r1-in-use");
        // Another locked package opened now shows nothing of this one, and G doesn't move it on.
        restore->openPath(index);
        QTRY_VERIFY(item(window->contentItem(), "passwordPanel")->isVisible());
        QVERIFY(!item(window->contentItem(), "restoreAnywayButton")->isVisible());
        window->contentItem()->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_G);
        restore->restoreAnyway();
        QCOMPARE(restore->step(), int(RestoreSteps::Check));
        restore->unlock("open sesame");
        QTRY_VERIFY_WITH_TIMEOUT(!restore->needsPassword() && finished(), 30000);
        QTRY_VERIFY(item(window->contentItem(), "restoreAnywayButton")->isVisible());
        QTest::keyClick(window, Qt::Key_G);
        QCOMPARE(restore->step(), int(RestoreSteps::Snapshot));
        QVERIFY(restore->outcomes().value(0).toMap().value("ok").toBool());

        // Closed after the check, it asks again when carrying on: the password is never saved.
        QVERIFY(!readFile(home + "/.local/state/omamove/restore/session.json").contains("AGE-SECRET-KEY"));
        RestoreFlow again(nullptr, home, dir.filePath("omarchy"), dir.filePath("skel"));
        QVERIFY(again.canResume());
        again.resume();
        QVERIFY(again.needsPassword());
        again.unlock("open sesame");
        QTRY_VERIFY_WITH_TIMEOUT(!again.needsPassword(), 30000);
        QCOMPARE(again.step(), int(RestoreSteps::Snapshot));
        const auto againFinished = [&] { return again.outcomes().value(again.step()).toMap().value("finished").toBool(); };
        while (again.step() != RestoreSteps::Secrets) {
            if (!againFinished()) {
                if (again.needsSudo())
                    again.giveSudoPassword("secret");
                else
                    again.run();
                QTRY_VERIFY_WITH_TIMEOUT(againFinished(), 30000);
            }
            again.next();
        }
        QStringList secretIds;
        for (const QVariant &row : again.checklist())
            secretIds << row.toMap().value("id").toString();
        QCOMPARE(secretIds, QStringList({"secrets.ssh", "secret.keyring", "browsers.chromium-family.secrets"}));
        // Sign-ins start unticked: signing in again is the safer default. Keys and the keyring are ticked.
        const auto tickedRow = [&](const QString &id) {
            for (const QVariant &row : again.checklist())
                if (row.toMap().value("id") == id)
                    return row.toMap().value("ticked").toBool();
            return false;
        };
        QVERIFY(tickedRow("secrets.ssh") && tickedRow("secret.keyring"));
        QVERIFY(!tickedRow("browsers.chromium-family.secrets"));
        again.setTicked("browsers.chromium-family.secrets", true);
        again.run();
        QTRY_VERIFY_WITH_TIMEOUT(againFinished(), 30000);
        QCOMPARE(readFile(home + "/.ssh/id_ed25519"), QByteArray("secret\n"));
        // The first login's own keyring and default apps give way to the package's.
        QCOMPARE(readFile(home + "/.local/share/keyrings/Default_keyring.keyring"), QByteArray("GnomeKeyring\n\r\0\nold keyring\n", 28));
        QCOMPARE(readFile(home + "/.config/mimeapps.list"), QByteArray("[Default Applications]\ntext/html=brave.desktop\n"));
        QCOMPARE(readFile(home + "/.config/chromium/Default/Login Data"), QByteArray("logins\n"));
        QCOMPARE(again.outcomes().value(RestoreSteps::Secrets).toMap().value("notes").toStringList(),
                 QStringList({"It has a password of its own: your old computer's login password, unless you changed it. Use that when asked to unlock it."}));
        // The keyring service is restarted, so the restored keyring is used without logging out.
        QVERIFY(readFile(fake + "/log").contains("systemctl --user restart gnome-keyring-daemon.service\n"));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
        qputenv("PATH", path);
    }

    void restoreFlowStopsOnAPackageItCantOpen() {
        QTemporaryDir dir;
        RestoreFlow restore(nullptr, dir.filePath("home"), dir.filePath("omarchy"), dir.filePath("skel"));
        restore.openPath(dir.filePath("nothing.omamove"));
        QVERIFY(!restore.active());
        QVERIFY(!restore.openError().isEmpty());
        QVERIFY(!restore.canResume());
        // Nothing is made in the home folder until a package opens.
        QVERIFY(!QFileInfo::exists(dir.filePath("home/.local/state/omamove")));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language, theme and home, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        put(dir.filePath("home"), "Documents/letter.txt", "dear");
        put(dir.filePath("omarchy/config"), "hypr/input.lua", "kb_layout = us\n");
        put(dir.filePath("home"), ".config/hypr/input.lua", "kb_layout = us,de\n");
        put(dir.filePath("home"), ".config/hypr/my-rules.lua", "windowrule = float\n");
        put(dir.filePath("omarchy/config"), "hypr/hyprland.lua", "-- Omarchy's\n");
        put(dir.filePath("home"), ".config/hypr/hyprland.lua", "require(\"hypr.my-rules\")\n");
        put(dir.filePath("home"), ".local/state/omarchy/toggles/screensaver-off", "");
        put(dir.filePath("home"), ".bashrc", "export DB_PASSWORD=correct" "horse\n");
        put(dir.filePath("home"), ".config/starship.toml", "format = 1\n");
        put(dir.filePath("home"), ".local/state/omarchy/toggles/hypr/bar-glassy.lua", "x\n");
        put(dir.filePath("home"), ".local/state/omarchy/current/theme.name", "gruvbox\n");
        put(dir.filePath("home"), ".config/omarchy/backgrounds/gruvbox/a.jpg", "jpeg");
        put(dir.filePath("home"), ".config/omarchy/backgrounds/gruvbox/b.jpg", "jpeg");
        put(dir.filePath("home"), ".local/share/fonts/Peyda/Peyda-Bold.ttf", "font");
        Backend backend(nullptr, dir.filePath("home"), dir.filePath("omarchy"));
        RestoreFlow restore(nullptr, dir.filePath("home"), dir.filePath("omarchy"), dir.filePath("skel"));

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("packModel", backend.model());
        engine.rootContext()->setContextProperty("restore", &restore);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // A button shows the pointing hand, so it reads as clickable; a disabled one doesn't.
        QQuickItem *pointed = nullptr;
        QList<QQuickItem *> walk{window->contentItem()};
        while (!walk.isEmpty() && !pointed) {
            QQuickItem *item = walk.takeFirst();
            if (!item->isVisible())
                continue;
            if (item->inherits("QQuickAbstractButton") && item->isEnabled() && item->width() > 0)
                pointed = item;
            walk += item->childItems();
        }
        QVERIFY(pointed);
        const QPoint middle = pointed->mapToScene(QPointF(pointed->width() / 2, pointed->height() / 2)).toPoint();
        QTest::mouseMove(window, middle);
        QTRY_COMPARE(window->cursor().shape(), Qt::PointingHandCursor);
        pointed->setEnabled(false);
        QTest::mouseMove(window, middle + QPoint(1, 0));
        QTRY_COMPARE(window->cursor().shape(), Qt::ArrowCursor);
        pointed->setEnabled(true);
        QTest::mouseMove(window, QPoint(1, 1));

        // Controls inherit the Omarchy font (the monospace family) at the
        // shell's text size.
        const QFont font = window->property("font").value<QFont>();
        QCOMPARE(font.family(), QString("monospace"));
        QCOMPARE(font.pixelSize(), theme.textSize());

        shot(window, "p1-start");
        // P scans, and the list takes the keyboard.
        QTest::keyClick(window, Qt::Key_P);
        QTRY_COMPARE_WITH_TIMEOUT(backend.page(), QString("choose"), 30000);
        auto *blocker = item(window->contentItem(), "packBlocker");
        QVERIFY(blocker);
        QCOMPARE(blocker->property("text").toString(), QString("Choose where to save the package."));
        QTRY_VERIFY(item(window->contentItem(), "itemList")->hasActiveFocus());
        const int ticked = backend.model()->selectedCount();
        QVERIFY(ticked > 0);
        QTest::keyClick(window, Qt::Key_Space);  // the first group, all of it
        QCOMPARE(backend.model()->selectedCount(), ticked - 1);  // Documents
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(backend.model()->selectedCount(), ticked);

        // E turns encryption on, and the password fields appear.
        backend.setDestination(dir.path());
        QTest::keyClick(window, Qt::Key_E);
        QVERIFY(backend.model()->encrypted());
        QTRY_VERIFY(item(window->contentItem(), "password")->isVisible());
        shot(window, "p2-encrypt");
        QCOMPARE(blocker->property("text").toString(), QString("Type a password for the package."));

        // The Pack caption reads on the accent: black on the fallback yellow.
        backend.model()->setEncrypted(false);
        auto *button = item(window->contentItem(), "packButton");
        QVERIFY(button);
        QTRY_VERIFY(button->isEnabled());
        QCOMPARE(button->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());
        QVERIFY(item(window->contentItem(), "heldBack")->isVisible());
        shot(window, "p2-choose");
        // Omarchy's settings show each changed file by name, with how much changed.
        QAbstractItemModel *model = backend.model();
        QStringList omarchy;
        for (int row = 0; row < model->rowCount(); ++row)
            if (model->data(model->index(row, 0), PackModel::LabelRole).toString() == QLatin1String("Omarchy & Hyprland")) {
                backend.model()->setExpanded(row, true);
                for (int child = row + 1; child < model->rowCount() && model->data(model->index(child, 0), PackModel::DepthRole).toInt() > 0; ++child)
                    omarchy << model->data(model->index(child, 0), PackModel::LabelRole).toString() + " | "
                                   + model->data(model->index(child, 0), PackModel::DetailRole).toString();
            }
        QCOMPARE(omarchy, QStringList({"Keyboard, mouse & touchpad | hypr/input.lua, 2 lines changed",
                                       "Hyprland's main settings | hypr/hyprland.lua, 2 lines changed",
                                       "hypr/my-rules.lua | added by you, needed by hypr/hyprland.lua",
                                       "Theme, icons, font, toggles & defaults | your switches, default agent and dictation, weather place, font choice and icon drawings",
                                       "Backgrounds & fonts | wallpapers and fonts you added"}));
        // Ticking hyprland.lua ticks the file it loads; that one can still be unticked alone.
        const auto rowLabelled = [&](const QString &label) {
            for (int row = 0; row < model->rowCount(); ++row)
                if (model->data(model->index(row, 0), PackModel::LabelRole).toString() == label)
                    return row;
            return -1;
        };
        const int hyprland = rowLabelled("Hyprland's main settings"), rules = rowLabelled("hypr/my-rules.lua");
        backend.model()->toggle(hyprland);
        backend.model()->toggle(rules);
        QCOMPARE(model->data(model->index(rules, 0), PackModel::CheckRole).toInt(), 0);
        backend.model()->toggle(hyprland);
        QCOMPARE(model->data(model->index(hyprland, 0), PackModel::CheckRole).toInt(), 2);
        QCOMPARE(model->data(model->index(rules, 0), PackModel::CheckRole).toInt(), 2);
        shot(window, "p2-choose-omarchy");
        // A settings file can be looked at first: only Omarchy's files, read when asked.
        const int input = rowLabelled("Keyboard, mouse & touchpad");
        QCOMPARE(backend.model()->preview(input), QString("kb_layout = us,de"));
        QCOMPARE(backend.model()->preview(rowLabelled("Omarchy & Hyprland")), QString());
        // V shows it for the selected row, the preview follows the keyboard, and Esc only closes it.
        auto *list = item(window->contentItem(), "itemList");
        auto *panel = item(window->contentItem(), "filePreview");
        list->setProperty("currentIndex", input);
        list->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_V);
        QTRY_VERIFY(panel->isVisible());
        shot(window, "p2-preview");
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(panel->property("visible").toBool(), true);
        QCOMPARE(list->property("currentIndex").toInt(), hyprland);
        const auto panelText = [&] {
            for (QQuickItem *child : panel->childItems())
                if (child->property("text").isValid())
                    return child->property("text").toString();
            return QString();
        };
        QCOMPARE(panelText(), QString("require(\"hypr.my-rules\")"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!panel->isVisible());
        QCOMPARE(backend.page(), QString("choose"));

        // The two rows of whole folders say what they hold, and their preview lists it.
        const int state = rowLabelled("Theme, icons, font, toggles & defaults");
        const int backgrounds = rowLabelled("Backgrounds & fonts");
        QCOMPARE(model->data(model->index(backgrounds, 0), PackModel::DetailRole).toString(), QString("wallpapers and fonts you added"));
        QCOMPARE(backend.model()->preview(state), QString("Theme gruvbox, icon set papercraft\nSwitches, 2 bytes: bar glassy, screensaver off"));
        QCOMPARE(backend.model()->preview(backgrounds), QString("Wallpapers, 8 bytes: a, b\nFonts, 4 bytes: Peyda Bold"));

        // The pointer opens a preview after a moment, and it goes once the pointer leaves the
        // row, even across a row with none of its own and straight out of the list.
        const auto centre = [&](int row) {
            QQuickItem *at = nullptr;
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, at), Q_ARG(int, row));
            return at ? at->mapToScene(QPointF(at->width() / 2, at->height() / 2)).toPoint() : QPoint();
        };
        QTest::mouseMove(window, centre(input));
        QTRY_VERIFY(panel->isVisible());
        QCOMPARE(panelText(), QString("kb_layout = us,de"));
        QTest::mouseMove(window, centre(rowLabelled("Omarchy & Hyprland")));
        QTest::mouseMove(window, QPoint(window->width() - 10, window->height() / 2));
        QTRY_VERIFY(!panel->isVisible());
        QTest::qWait(800);
        QVERIFY(!panel->isVisible());
        QTest::mouseMove(window, centre(backgrounds));
        QTRY_VERIFY(panel->isVisible());
        shot(window, "p2-preview-contents");
        QTest::mouseMove(window, QPoint(window->width() - 10, window->height() / 2));
        QTRY_VERIFY(!panel->isVisible());
        // Sizes stay whole inside the list in the smallest window, with large text too.
        const QSize usual = window->size();
        for (const int text : {12, 18}) {
            QVERIFY(write(dir.path() + "/user-shell.toml", "[font]\nbase-size = " + QByteArray::number(text) + "\n"));
            QTRY_COMPARE(theme.textSize(), text);
            window->resize(window->minimumSize());
            QTest::qWait(100);
            shot(window, QString("p2-smallest-%1").arg(text));
            int sizes = 0;
            QList<QQuickItem *> walk{list};
            while (!walk.isEmpty()) {
                QQuickItem *label = walk.takeFirst();
                walk += label->childItems();
                if (label->objectName() != QLatin1String("rowSize") || !label->isVisible())
                    continue;
                ++sizes;
                QVERIFY(label->width() >= label->implicitWidth());
                QVERIFY(label->mapToItem(list, QPointF(label->width(), 0)).x() <= list->width());
            }
            QVERIFY(sizes > 1);
        }
        QVERIFY(write(dir.path() + "/user-shell.toml", "[font]\nbase-size = 12\n"));
        QTRY_COMPARE(theme.textSize(), 12);
        window->resize(usual);
        if (!qEnvironmentVariableIsEmpty("OMAMOVE_SHOTS")) {
            // Only to look at: the packing screen, then how it ended.
            backend.pack();
            shot(window, "p3-packing");
            QTRY_COMPARE_WITH_TIMEOUT(backend.page(), QString("packed"), 30000);
            shot(window, "p3-packed");
            QCoreApplication::removeTranslator(&translator);
            return;
        }

        // Once an encrypted package is done its password is forgotten, and the fields show it.
        backend.model()->setEncrypted(true);
        auto *password = window->findChild<QQuickItem *>("password"), *again = window->findChild<QQuickItem *>("passwordAgain");
        for (QQuickItem *field : {password, again}) {
            QTRY_VERIFY(field && field->isVisible());
            field->forceActiveFocus();
            for (const char letter : QByteArray("made up"))
                QTest::keyClick(window, letter);
        }
        QCOMPARE(backend.property("passwordAgain").toString(), QString("made up"));
        // Tab goes on to the tick, Space ticks it, and it comes round to the list again.
        QTest::keyClick(window, Qt::Key_Tab);
        QTRY_VERIFY(item(window->contentItem(), "passwordSaved")->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Space);
        QVERIFY(backend.property("passwordSaved").toBool());
        QCOMPARE(backend.packBlocker(), QString());
        QSet<QString> reached;
        for (int i = 0; i < 14 && !list->hasActiveFocus(); ++i) {
            QTest::keyClick(window, Qt::Key_Tab);
            if (window->activeFocusItem())
                reached << window->activeFocusItem()->objectName();
        }
        QVERIFY(list->hasActiveFocus());
        QVERIFY(reached.contains("packButton"));
        for (int i = 0; i < 6 && !item(window->contentItem(), "encryptSwitch")->hasActiveFocus(); ++i)
            QTest::keyClick(window, Qt::Key_Tab);
        QVERIFY(item(window->contentItem(), "encryptSwitch")->hasActiveFocus());
        again->forceActiveFocus();
        backend.pack();
        QTRY_COMPARE_WITH_TIMEOUT(backend.page(), QString("packed"), 30000);
        QVERIFY(backend.packageSize() > 0);
        // The hidden field doesn't keep the keyboard, so the keys work here.
        QTRY_VERIFY(!again->hasActiveFocus());
        {
            auto *help = window->findChild<QObject *>("help");
            QTest::keyClick(window, '?');
            QTRY_VERIFY(help->property("opened").toBool());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(!help->property("visible").toBool());
        }
        QCOMPARE(password->property("text").toString(), QString());
        QCOMPARE(again->property("text").toString(), QString());
        QVERIFY(!backend.property("passwordSaved").toBool());
        QCOMPARE(backend.packBlocker(), QString("Type a password for the package."));
        backend.model()->setEncrypted(false);
        backend.backToStart();
        QCOMPARE(backend.page(), QString("choose"));
        list->forceActiveFocus();

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        QCOMPARE(backend.page(), QString("choose"));
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(backend.page(), QString("start"));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

// Run under the helper's name, the test program asks for the password the way the app's helper does,
// so a separate process can be tested as a caller.
#define main testMain
QTEST_MAIN(OmamoveTests)
#undef main
int main(int argc, char *argv[])
{
    if (argc > 0 && QFileInfo(QString::fromLocal8Bit(argv[0])).fileName() == QLatin1String(Askpass::helperName)) {
        QCoreApplication helper(argc, argv);
        return Askpass::answer();
    }
    return testMain(argc, argv);
}
#include "omamove_tests.moc"

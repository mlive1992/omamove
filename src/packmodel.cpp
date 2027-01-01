#include "packmodel.h"

#include <algorithm>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QJsonArray>
#include <QJsonDocument>

namespace {

// Catalogue labels are English in the data and translated when shown, so a
// language switch reaches them too.
QString translated(const QString &text)
{
    return QCoreApplication::translate("Omamove", text.toUtf8().constData());
}

QByteArray lines(const QStringList &list)
{
    return list.isEmpty() ? QByteArray() : list.join('\n').toUtf8() + '\n';
}

}

PackModel::PackModel(QObject *parent) : QAbstractListModel(parent) {}

namespace {

QJsonObject readJson(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QJsonObject manifest(const QString &home, const QString &folder)
{
    return readJson(home + '/' + folder + QStringLiteral("/manifest.json"));
}

// Each plugin that was on, by the id in its manifest: on the bar, in its section after the
// widget before it; or switched on elsewhere, as the shell's plugins list has it.
QJsonArray pluginPlaces(const QString &home, const QList<SystemFacts::Source> &plugins)
{
    const QJsonObject shell = readJson(home + QStringLiteral("/.config/omarchy/shell.json"));
    const QJsonObject layout = shell.value("bar").toObject().value("layout").toObject();
    QJsonArray placed;
    for (const SystemFacts::Source &source : plugins) {
        const QString id = manifest(home, QStringLiteral(".config/omarchy/plugins/") + source.name).value("id").toString();
        if (id.isEmpty())
            continue;
        QJsonObject place{{"folder", source.name}, {"id", id}};
        bool on = false;
        for (auto section = layout.begin(); section != layout.end() && !on; ++section) {
            const QJsonArray widgets = section.value().toArray();
            for (qsizetype i = 0; i < widgets.size() && !on; ++i)
                if (widgets[i].toObject().value("id").toString() == id) {
                    on = true;
                    place.insert("section", section.key());
                    if (i > 0)
                        place.insert("after", widgets[i - 1].toObject().value("id").toString());
                }
        }
        for (const QJsonValue &enabled : shell.value("plugins").toArray())
            on = on || enabled.toObject().value("id").toString() == id;
        if (on)
            placed.append(place);
    }
    return placed;
}

}  // namespace

// A row whose every file holds a token is locked like a secret, and ticks itself once the
// package is encrypted, when it would have been ticked without one.
void PackModel::lockTokens(Entry *entry)
{
    if (entry->secret || entry->item.tokens.isEmpty() || entry->item.tokens.size() < entry->item.files)
        return;
    entry->wanted = entry->selected;
    entry->secret = true;
    entry->selected = false;
}

Scanner::Item PackModel::packed(const Entry &entry) const
{
    Scanner::Item item = entry.item;
    if (m_encrypted)
        return item;
    for (const Scanner::Token &token : entry.item.tokens) {
        item.paths.removeAll(token.path);
        if (!item.tree.isEmpty())
            item.excluded << token.path;
        item.size -= token.size;
        --item.files;
    }
    return item;
}

void PackModel::setContents(const QList<Scanner::Item> &items, const QJsonObject &catalogue,
                            const SystemFacts::Lists &lists, const QString &noted, const QString &home)
{
    m_home = home;
    m_names = catalogue.value(QStringLiteral("fileNames")).toObject();
    QList<Entry> entries;
    for (const Scanner::Item &item : items) {
        Entry entry;
        entry.item = item;
        entry.secret = item.travel == QLatin1String("secret");
        if (item.hardware)
            entry.tags << QStringLiteral("hardware");
        if (item.large)
            entry.tags << QStringLiteral("large");
        entry.selected = !entry.secret && !item.hardware && item.group != QLatin1String("other");
        lockTokens(&entry);
        entries << entry;
    }

    // Reinstall later: lists stored in the report, and what was made by hand
    // packed as files.
    const auto addList = [&](const QString &id, const QString &label, const QString &file, const QByteArray &data,
                             int count, const QStringList &paths = {}) {
        if (count == 0)
            return;
        Entry entry;
        entry.item.id = id;
        entry.item.group = QStringLiteral("reinstall");
        entry.item.label = label;
        entry.item.travel = QStringLiteral("copy");
        entry.item.paths = paths;
        entry.item.files = int(paths.size());
        for (const QString &path : paths)
            entry.item.size += QFileInfo(home + '/' + path).size();
        entry.tags << QStringLiteral("reinstall");
        entry.selected = true;
        entry.count = count;
        entry.reportName = file;
        entry.reportData = data;
        entries << entry;
    };
    addList("reinstall.repo", QT_TR_NOOP("Packages"), "packages.txt", lines(lists.repo), int(lists.repo.size()));
    addList("reinstall.aur", QT_TR_NOOP("AUR packages"), "aur.txt", lines(lists.aur), int(lists.aur.size()));
    addList("reinstall.flatpak", QT_TR_NOOP("Flatpak apps"), "flatpak.txt", lines(lists.flatpak), int(lists.flatpak.size()));
    QJsonArray webApps;
    QStringList icons;
    for (const SystemFacts::WebApp &app : lists.webApps) {
        webApps.append(QJsonObject{{"name", app.name}, {"url", app.url}, {"icon", app.icon}, {"iconFile", app.iconFile}});
        if (!app.iconFile.isEmpty())
            icons << app.iconFile;
    }
    addList("reinstall.webapps", QT_TR_NOOP("Web apps"), "webapps.json", QJsonDocument(webApps).toJson(), int(webApps.size()), icons);

    const auto addSources = [&](const QString &kind, const QList<SystemFacts::Source> &sources, const QString &label,
                                const QString &madeLabel, const QString &changedLabel, const QString &folder) {
        QJsonArray listed;
        for (const SystemFacts::Source &source : sources) {
            if (source.kind != QLatin1String("hand-made")) {
                QJsonObject entry{{"name", source.name}, {"kind", source.kind}, {"url", source.url}, {"target", source.target}};
                if (const QString about = manifest(home, folder + '/' + source.name).value("description").toString(); !about.isEmpty())
                    entry.insert("description", about);
                if (!source.commit.isEmpty())
                    entry.insert("commit", source.commit);
                listed.append(entry);
                if (source.changed.isEmpty())
                    continue;
            }
            // Packed as files: one made by hand whole, one from git only where the user changed it.
            const bool changed = !source.changed.isEmpty();
            Scanner::Item item;
            item.id = QStringLiteral("%1.%2.%3").arg(changed ? QStringLiteral("changes") : QStringLiteral("handmade"), kind, source.name);
            item.group = QStringLiteral("reinstall");
            item.label = source.name;
            item.travel = QStringLiteral("copy");
            if (changed) {
                item.hint = changedLabel;
                for (const QString &file : source.changed)
                    item.paths << folder + '/' + source.name + '/' + file;
            } else {
                item.tree = folder + '/' + source.name;
            }
            Scanner::forEachFile(home, item, [&](const QString &rel) {
                item.size += QFileInfo(home + '/' + rel).size();
                ++item.files;
            });
            Entry entry;
            entry.item = item;
            entry.detail = changed ? changedLabel : madeLabel;
            entry.tags << QStringLiteral("handmade");
            entry.selected = true;
            Scanner::findTokens(home, &entry.item);
            lockTokens(&entry);
            entries << entry;
        }
        addList("reinstall." + kind, label, kind + ".json", QJsonDocument(listed).toJson(), int(listed.size()));
    };
    addSources("plugins", lists.plugins, QT_TR_NOOP("Plugins"), QT_TR_NOOP("Plugin made by hand"), QT_TR_NOOP("Your changes to this plugin"), ".config/omarchy/plugins");
    addSources("themes", lists.themes, QT_TR_NOOP("Themes"), QT_TR_NOOP("Theme made by hand"), QT_TR_NOOP("Your changes to this theme"), ".config/omarchy/themes");

    // Not choices: what's only written down travels always, and so do the apps' launcher names,
    // which the restore shows each app by.
    m_always.clear();
    if (!noted.isEmpty())
        m_always << qMakePair(QStringLiteral("not-copied.txt"), noted.toUtf8());
    QJsonArray apps;
    for (const QString &package : lists.repo + lists.aur) {
        QJsonObject app{{"package", package}, {"system", lists.system.contains(package)}};
        if (lists.names.contains(package))
            app.insert("name", lists.names.value(package));
        // The version and website say what the computer had, should the restore not find it by name.
        const SystemFacts::PackageInfo info = lists.packages.value(package);
        for (const auto &[key, value] : {std::pair{"version", info.version}, std::pair{"description", info.description}, std::pair{"url", info.url}})
            if (!value.isEmpty())
                app.insert(QLatin1String(key), value);
        apps.append(app);
    }
    if (!apps.isEmpty())
        m_always << qMakePair(QStringLiteral("apps.json"), QJsonDocument(apps).toJson());
    // Where each plugin was on, so the restore can switch it back on there.
    if (const QJsonArray placed = pluginPlaces(home, lists.plugins); !placed.isEmpty())
        m_always << qMakePair(QStringLiteral("bar.json"), QJsonDocument(placed).toJson());

    // Rows: each group in the catalogue's order, then its apps and items.
    QList<Row> rows;
    for (const QJsonValue &value : catalogue.value("groups").toArray()) {
        const QString group = value.toObject().value("id").toString();
        QList<int> inGroup;
        for (int i = 0; i < entries.size(); ++i)
            if (entries[i].item.group == group)
                inGroup << i;
        if (inGroup.isEmpty())
            continue;
        Row header;
        header.kind = QStringLiteral("group");
        header.label = value.toObject().value("label").toString();
        header.entries = inGroup;
        header.expanded = rows.isEmpty();  // only the first group starts open
        const int headerRow = int(rows.size());
        rows << header;

        // Items of one app sit together under it, in the order the app first appears.
        const bool grouped = group != QLatin1String("reinstall");
        QStringList apps;
        for (int i : inGroup)
            if (!apps.contains(entries[i].item.app))
                apps << entries[i].item.app;
        for (const QString &app : apps) {
            QList<int> ofApp;
            for (int i : inGroup)
                if (entries[i].item.app == app)
                    ofApp << i;
            int parent = headerRow;
            if (grouped && !app.isEmpty() && ofApp.size() > 1) {
                Row appRow;
                appRow.kind = QStringLiteral("app");
                appRow.depth = 1;
                appRow.label = app;
                appRow.parent = headerRow;
                appRow.entries = ofApp;
                appRow.expanded = true;
                parent = int(rows.size());
                rows << appRow;
            }
            for (int i : ofApp) {
                const Scanner::Item &item = entries[i].item;
                Row row;
                row.kind = QStringLiteral("item");
                row.depth = parent == headerRow ? 1 : 2;
                row.parent = parent;
                row.entry = i;
                row.entries = {i};
                const bool alone = parent == headerRow && grouped && !item.app.isEmpty();
                row.label = alone ? item.app : item.label;
                row.detail = alone ? item.label : grouped ? item.hint : entries[i].detail;
                rows << row;
            }
        }
    }
    for (const Entry &entry : std::as_const(entries))
        for (const QString &id : entry.item.needs)
            for (Entry &needed : entries)
                if (needed.item.id == id)
                    needed.neededBy = entry.item.label;

    beginResetModel();
    m_entries = entries;
    m_rows = rows;
    m_encrypted = false;
    endResetModel();
    emit selectionChanged();
    emit encryptedChanged();
}

int PackModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

bool PackModel::shown(int row) const
{
    const Row &r = m_rows[row];
    for (int up = r.parent; up >= 0; up = m_rows[up].parent)
        if (!m_rows[up].expanded)
            return false;
    return true;
}

QString PackModel::itemDetail(const Row &row) const
{
    if (row.kind == QLatin1String("item") && m_entries[row.entry].count >= 0)
        return tr("%Ln to reinstall", nullptr, m_entries[row.entry].count);
    if (const int differs = row.kind == QLatin1String("item") ? m_entries[row.entry].item.differs : -1; differs >= 0) {
        QString hint = differs > 0 ? tr("%Ln lines changed", nullptr, differs) : tr("added by you");
        if (const QString &by = m_entries[row.entry].neededBy; !by.isEmpty())
            hint = tr("%1, %2").arg(hint, tr("needed by %1").arg(by));
        return row.detail.isEmpty() ? hint : tr("%1, %2").arg(row.detail, hint);
    }
    return translated(row.detail);
}

QVariant PackModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const Row &row = m_rows[index.row()];
    int selected = 0, selectable = 0, locked = 0;
    qint64 size = 0;
    QMap<QString, int> tagCounts;
    for (int i : row.entries) {
        const Entry &entry = m_entries[i];
        if (!this->selectable(entry))
            ++locked;
        else
            ++selectable;
        if (entry.selected)
            ++selected;
        size += entry.item.size;
        for (const QString &tag : entry.tags)
            ++tagCounts[tag];
    }

    switch (role) {
    case KindRole:
        return row.kind;
    case DepthRole:
        return row.depth;
    case LabelRole:
        return translated(row.label);
    case DetailRole: {
        const QString detail = itemDetail(row);
        if (row.kind != QLatin1String("item") || m_encrypted || m_entries[row.entry].item.tokens.isEmpty())
            return detail;
        const Entry &entry = m_entries[row.entry];
        const QString held = entry.secret ? tr("needs encryption: %1").arg(translated(entry.item.tokens.first().kind))
                                          : tr("%Ln files need encryption", nullptr, int(entry.item.tokens.size()));
        return detail.isEmpty() ? held : tr("%1, %2").arg(detail, held);
    }
    case TagsRole: {
        QVariantList tags;
        for (auto it = tagCounts.begin(); it != tagCounts.end(); ++it)
            tags << QVariantMap{{"kind", it.key()}, {"count", row.kind == QLatin1String("item") ? 0 : it.value()}};
        return tags;
    }
    case SizeRole:
        return row.kind == QLatin1String("item") ? m_entries[row.entry].item.size : size;
    case CheckRole:
        if (row.kind == QLatin1String("item"))
            return m_entries[row.entry].selected ? 2 : 0;
        return selected == 0 ? 0 : selected == selectable ? 2 : 1;
    case LockedRole:
        return selectable == 0 && locked > 0;
    case ExpandedRole:
        return row.expanded;
    case ShownRole:
        return shown(index.row());
    case SelectedRole:
        return selected;
    case TotalRole:
        return selectable + locked;
    }
    return {};
}

QHash<int, QByteArray> PackModel::roleNames() const
{
    return {{KindRole, "kind"},         {DepthRole, "depth"},       {LabelRole, "label"},
            {DetailRole, "detail"},     {TagsRole, "tags"},         {SizeRole, "size"},
            {CheckRole, "check"},       {LockedRole, "locked"},     {ExpandedRole, "expanded"},
            {ShownRole, "shown"},       {SelectedRole, "selected"}, {TotalRole, "total"}};
}

void PackModel::select(const QList<int> &entries, bool on)
{
    for (int i : entries) {
        if (!selectable(m_entries[i]))
            continue;
        m_entries[i].selected = on;
        // A file Hyprland loads from this one comes with it; unticking it alone stays possible.
        if (on)
            for (const QString &id : m_entries[i].item.needs)
                for (Entry &needed : m_entries)
                    if (needed.item.id == id && selectable(needed))
                        needed.selected = true;
    }
}

void PackModel::toggle(int row)
{
    if (row < 0 || row >= m_rows.size())
        return;
    const QList<int> &entries = m_rows[row].entries;
    // A locked secret asks for encryption: ticking it turns encryption on.
    if (!m_encrypted && std::any_of(entries.begin(), entries.end(), [&](int i) { return m_entries[i].secret; })
        && std::none_of(entries.begin(), entries.end(), [&](int i) { return !m_entries[i].secret; })) {
        setEncrypted(true);
        select(entries, true);
        refresh();
        return;
    }
    const bool all = data(index(row), CheckRole).toInt() == 2;
    select(entries, !all);
    refresh();
}

void PackModel::setExpanded(int row, bool expanded)
{
    if (row < 0 || row >= m_rows.size() || m_rows[row].kind == QLatin1String("item") || m_rows[row].expanded == expanded)
        return;
    m_rows[row].expanded = expanded;
    emit dataChanged(index(0), index(int(m_rows.size()) - 1), {ExpandedRole, ShownRole});
}

int PackModel::nextShown(int row, int step) const
{
    for (int i = row + step; i >= 0 && i < m_rows.size(); i += step)
        if (shown(i))
            return i;
    return row;
}

void PackModel::refresh()
{
    if (!m_rows.isEmpty())
        emit dataChanged(index(0), index(int(m_rows.size()) - 1));
    emit selectionChanged();
}

QString PackModel::preview(int row) const
{
    if (row < 0 || row >= m_rows.size() || m_rows[row].kind != QLatin1String("item"))
        return {};
    const Scanner::Item &item = m_entries[m_rows[row].entry].item;
    // Which file holds what, and where; never the value.
    if (!item.tokens.isEmpty() && !m_encrypted) {
        QStringList lines{tr("Only an encrypted package can hold these:")};
        const int shown = 12;
        for (const Scanner::Token &token : item.tokens.mid(0, shown))
            lines << tr("~/%1, line %2: %3").arg(token.path, QLocale().toString(token.line), translated(token.kind));
        if (item.tokens.size() > shown)
            lines << tr("and %Ln more", nullptr, int(item.tokens.size()) - shown);
        return lines.join('\n');
    }
    if (item.differs < 0 && !item.hint.isEmpty())
        return contents(item);
    if (item.differs < 0 || item.paths.size() != 1)
        return {};
    // Read only when asked, and only the start: a preview, not the file.
    QFile file(m_home + '/' + item.paths.first());
    if (!file.open(QIODevice::ReadOnly))
        return tr("This file can't be read.");
    const QByteArray head = file.read(16 * 1024);
    if (head.contains('\0'))
        return tr("Not a text file.");
    const int shown = 40;
    QStringList lines = QString::fromUtf8(head).split('\n');
    const bool cut = lines.size() > shown || file.size() > head.size();
    if (lines.size() > shown)
        lines.resize(shown);
    for (QString &line : lines)
        if (line.size() > 160)
            line = line.left(160) + QStringLiteral("…");
    while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
        lines.removeLast();
    if (cut)
        lines << QStringLiteral("…");
    return lines.join('\n');
}

// A row of several folders, one line each: its plain name, size, and what's in it by name,
// or by subfolder with a count when there are many files.
QString PackModel::contents(const Scanner::Item &item) const
{
    QStringList roots;
    QHash<QString, QStringList> below;
    QHash<QString, qint64> sizes;
    for (const QString &path : item.paths) {
        QString root;
        for (auto it = m_names.begin(); it != m_names.end(); ++it)
            if (path.startsWith(it.key() + '/') && it.key().size() > root.size())
                root = it.key();
        if (root.isEmpty())
            root = QFileInfo(path).path();
        if (!below.contains(root))
            roots << root;
        below[root] << path.mid(root.size() + 1);
        sizes[root] += QFileInfo(m_home + '/' + path).size();
    }
    const auto plain = [](QString name) { return QFileInfo(name).completeBaseName().replace('-', ' ').replace('_', ' '); };
    QStringList lines;
    if (item.id == QLatin1String("omarchy.state")) {
        const auto current = [&](const QString &file) {
            QFile f(m_home + QStringLiteral("/.local/state/omarchy/current/") + file);
            return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
        };
        if (const QString theme = current(QStringLiteral("theme.name")); !theme.isEmpty()) {
            const QString icons = current(QStringLiteral("icons.name"));
            lines << tr("Theme %1, icon set %2").arg(theme, icons.isEmpty() ? QStringLiteral("papercraft") : icons);
        }
    }
    for (const QString &root : std::as_const(roots)) {
        const QStringList &files = below[root];
        QStringList names;
        for (const QString &file : files)
            names << plain(file);
        names.removeDuplicates();
        names.sort(Qt::CaseInsensitive);
        if (files.size() > 12 || names.size() < files.size()) {
            // Too many to name, or names repeat in subfolders: count them by their first folder.
            QMap<QString, int> counts;
            for (const QString &file : files)
                ++counts[file.contains('/') ? file.section('/', 0, 0) : plain(file)];
            names.clear();
            for (auto it = counts.begin(); it != counts.end(); ++it)
                names << (it.value() > 1 ? tr("%1 (%2)").arg(it.key()).arg(it.value()) : it.key());
        }
        const int shown = 8;
        if (names.size() > shown) {
            const int more = int(names.size()) - shown;
            names.resize(shown);
            names << tr("%Ln more", nullptr, more);
        }
        const QString name = m_names.value(root).toString();
        lines << tr("%1, %2: %3").arg(name.isEmpty() ? root : translated(name),
                                      QLocale().formattedDataSize(sizes[root], 0, QLocale::DataSizeSIFormat),
                                      names.join(tr(", ")));
    }
    return lines.join('\n');
}

qint64 PackModel::selectedSize() const
{
    qint64 size = 0;
    for (const Entry &entry : m_entries)
        if (entry.selected)
            size += packed(entry).size;
    return size;
}

int PackModel::selectedCount() const
{
    return int(std::count_if(m_entries.begin(), m_entries.end(),
                             [](const Entry &entry) { return entry.selected; }));
}

int PackModel::lockedCount() const
{
    return int(std::count_if(m_entries.begin(), m_entries.end(), [](const Entry &entry) { return entry.secret; }));
}

QStringList PackModel::tagKinds() const
{
    QStringList kinds;
    for (const Entry &entry : m_entries)
        kinds << entry.tags;
    kinds.removeDuplicates();
    return kinds;
}

void PackModel::setEncrypted(bool encrypted)
{
    if (encrypted == m_encrypted)
        return;
    m_encrypted = encrypted;
    for (Entry &entry : m_entries)
        if (entry.secret)
            entry.selected = encrypted && entry.wanted;
    emit encryptedChanged();
    refresh();
}

QList<Scanner::Item> PackModel::selectedItems() const
{
    QList<Scanner::Item> items;
    for (const Entry &entry : m_entries)
        if (entry.selected && (entry.item.files > 0 || !entry.item.tree.isEmpty()))
            items << packed(entry);
    return items;
}

int PackModel::heldBackCount() const
{
    int count = 0;
    if (!m_encrypted)
        for (const Entry &entry : m_entries)
            if (entry.selected || entry.wanted)
                count += int(entry.item.tokens.size());
    return count;
}

QVariantList PackModel::packingGroups() const
{
    QVariantList groups;
    for (const Row &row : m_rows) {
        if (row.kind != QLatin1String("group"))
            continue;
        for (const int i : row.entries) {
            const Entry &entry = m_entries[i];
            if (entry.selected && (entry.item.files > 0 || !entry.item.tree.isEmpty())) {
                groups << QVariantMap{{"group", entry.item.group}, {"label", translated(row.label)}};
                break;
            }
        }
    }
    return groups;
}

QList<QPair<QString, QByteArray>> PackModel::report() const
{
    QList<QPair<QString, QByteArray>> files = m_always;
    for (const Entry &entry : m_entries)
        if (entry.selected && !entry.reportName.isEmpty())
            files << qMakePair(entry.reportName, entry.reportData);
    return files;
}

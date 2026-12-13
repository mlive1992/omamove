#include "packmodel.h"

#include <algorithm>

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

namespace {

// Catalogue labels are English in the data and translated when shown, so a
// language switch reaches them too.
QString translated(const QString &text)
{
    return QCoreApplication::translate("Omamove", text.toUtf8().constData());
}

// Omarchy ships defaults only for these groups, so only there does "changed"
// tell the user something (§6.2).
bool hasDefaults(const QString &group)
{
    return group == QLatin1String("omarchy") || group == QLatin1String("apps");
}

QByteArray lines(const QStringList &list)
{
    return list.isEmpty() ? QByteArray() : list.join('\n').toUtf8() + '\n';
}

}

PackModel::PackModel(QObject *parent) : QAbstractListModel(parent) {}

void PackModel::setContents(const QList<Scanner::Item> &items, const QJsonObject &catalogue,
                            const SystemFacts::Lists &lists, const QString &noted, const QString &home)
{
    QList<Entry> entries;
    for (const Scanner::Item &item : items) {
        Entry entry;
        entry.item = item;
        entry.secret = item.travel == QLatin1String("secret");
        if (hasDefaults(item.group) && item.changed)
            entry.tags << QStringLiteral("changed");
        if (item.hardware)
            entry.tags << QStringLiteral("hardware");
        if (item.large)
            entry.tags << QStringLiteral("large");
        entry.selected = !entry.secret && !item.hardware && item.group != QLatin1String("other");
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
                                const QString &madeLabel, const QString &folder) {
        QJsonArray listed;
        for (const SystemFacts::Source &source : sources) {
            if (source.kind != QLatin1String("hand-made")) {
                listed.append(QJsonObject{{"name", source.name}, {"kind", source.kind}, {"url", source.url}, {"target", source.target}});
                continue;
            }
            Scanner::Item item;
            item.id = QStringLiteral("handmade.%1.%2").arg(kind, source.name);
            item.group = QStringLiteral("reinstall");
            item.label = source.name;
            item.travel = QStringLiteral("copy");
            item.tree = folder + '/' + source.name;
            Scanner::forEachFile(home, item, [&](const QString &rel) {
                item.size += QFileInfo(home + '/' + rel).size();
                ++item.files;
            });
            Entry entry;
            entry.item = item;
            entry.detail = madeLabel;
            entry.tags << QStringLiteral("handmade");
            entry.selected = true;
            entries << entry;
        }
        addList("reinstall." + kind, label, kind + ".json", QJsonDocument(listed).toJson(), int(listed.size()));
    };
    addSources("plugins", lists.plugins, QT_TR_NOOP("Plugins"), QT_TR_NOOP("Plugin made by hand"), ".config/omarchy/plugins");
    addSources("themes", lists.themes, QT_TR_NOOP("Themes"), QT_TR_NOOP("Theme made by hand"), ".config/omarchy/themes");

    if (!noted.isEmpty()) {
        Entry entry;
        entry.item.id = QStringLiteral("noted.report");
        entry.item.group = QStringLiteral("noted");
        entry.item.label = QT_TR_NOOP("Boot menu, snapshots, fingerprint, disk layout");
        entry.item.travel = QStringLiteral("copy");
        entry.tags << QStringLiteral("note");
        entry.selected = true;
        entry.reportName = QStringLiteral("not-copied.txt");
        entry.reportData = noted.toUtf8();
        entries << entry;
    }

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
                row.detail = alone ? item.label : grouped ? QString() : entries[i].detail;
                rows << row;
            }
        }
    }

    beginResetModel();
    m_entries = entries;
    m_rows = rows;
    m_encrypted = false;
    for (Entry &entry : m_entries)
        entry.filtered = m_changedOnly && hasDefaults(entry.item.group) && !entry.item.changed;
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
    if (std::all_of(r.entries.begin(), r.entries.end(), [&](int i) { return m_entries[i].filtered; }))
        return false;
    for (int up = r.parent; up >= 0; up = m_rows[up].parent)
        if (!m_rows[up].expanded)
            return false;
    return true;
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
        if (entry.filtered)
            continue;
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
    case DetailRole:
        if (row.kind == QLatin1String("item") && m_entries[row.entry].count >= 0)
            return tr("%Ln to reinstall", nullptr, m_entries[row.entry].count);
        return translated(row.detail);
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
    for (int i : entries)
        if (selectable(m_entries[i]) && !m_entries[i].filtered)
            m_entries[i].selected = on;
}

void PackModel::toggle(int row)
{
    if (row < 0 || row >= m_rows.size())
        return;
    const QList<int> &entries = m_rows[row].entries;
    // A locked secret asks for encryption: ticking it turns encryption on.
    if (!m_encrypted && std::any_of(entries.begin(), entries.end(), [&](int i) { return m_entries[i].secret; })
        && std::none_of(entries.begin(), entries.end(), [&](int i) { return !m_entries[i].secret && !m_entries[i].filtered; })) {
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

qint64 PackModel::selectedSize() const
{
    qint64 size = 0;
    for (const Entry &entry : m_entries)
        if (entry.selected && !entry.filtered)
            size += entry.item.size;
    return size;
}

int PackModel::selectedCount() const
{
    return int(std::count_if(m_entries.begin(), m_entries.end(),
                             [](const Entry &entry) { return entry.selected && !entry.filtered; }));
}

int PackModel::lockedCount() const
{
    return int(std::count_if(m_entries.begin(), m_entries.end(), [](const Entry &entry) { return entry.secret; }));
}

void PackModel::setEncrypted(bool encrypted)
{
    if (encrypted == m_encrypted)
        return;
    m_encrypted = encrypted;
    if (!encrypted)
        for (Entry &entry : m_entries)
            if (entry.secret)
                entry.selected = false;
    emit encryptedChanged();
    refresh();
}

void PackModel::setChangedOnly(bool changedOnly)
{
    if (changedOnly == m_changedOnly)
        return;
    m_changedOnly = changedOnly;
    for (Entry &entry : m_entries)
        entry.filtered = changedOnly && hasDefaults(entry.item.group) && !entry.item.changed;
    emit changedOnlyChanged();
    refresh();
}

QList<Scanner::Item> PackModel::selectedItems() const
{
    QList<Scanner::Item> items;
    for (const Entry &entry : m_entries)
        if (entry.selected && !entry.filtered && (entry.item.files > 0 || !entry.item.tree.isEmpty()))
            items << entry.item;
    return items;
}

QVariantList PackModel::packingGroups() const
{
    QVariantList groups;
    for (const Row &row : m_rows) {
        if (row.kind != QLatin1String("group"))
            continue;
        for (const int i : row.entries) {
            const Entry &entry = m_entries[i];
            if (entry.selected && !entry.filtered && (entry.item.files > 0 || !entry.item.tree.isEmpty())) {
                groups << QVariantMap{{"group", entry.item.group}, {"label", translated(row.label)}};
                break;
            }
        }
    }
    return groups;
}

QList<QPair<QString, QByteArray>> PackModel::report() const
{
    QList<QPair<QString, QByteArray>> files;
    for (const Entry &entry : m_entries)
        if (entry.selected && !entry.reportName.isEmpty())
            files << qMakePair(entry.reportName, entry.reportData);
    return files;
}

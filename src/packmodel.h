#pragma once

#include "scanner.h"
#include "systemfacts.h"

#include <QAbstractListModel>
#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QPair>

// The Choose screen's list (design §5.1, sketch screen 2): groups, apps inside
// a group, and items, with what is ticked. Secrets stay locked until the
// package is encrypted; ticking one turns encryption on.
class PackModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(qint64 selectedSize READ selectedSize NOTIFY selectionChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged)
    Q_PROPERTY(int itemCount READ itemCount NOTIFY selectionChanged)
    Q_PROPERTY(int lockedCount READ lockedCount NOTIFY selectionChanged)
    // The kinds of tag the list has, for its legend.
    Q_PROPERTY(QStringList tagKinds READ tagKinds NOTIFY selectionChanged)
    // Files left out of an unencrypted package because they look like they hold a token or password.
    Q_PROPERTY(int heldBackCount READ heldBackCount NOTIFY selectionChanged)
    Q_PROPERTY(bool encrypted READ encrypted WRITE setEncrypted NOTIFY encryptedChanged)

public:
    enum Role {
        KindRole = Qt::UserRole + 1,  // "group", "app" or "item"
        DepthRole,
        LabelRole,
        DetailRole,
        TagsRole,       // [{kind, count}]; a group counts its items' tags
        SizeRole,       // what's ticked, for groups and apps; the item's own size otherwise
        CheckRole,      // 0 none, 1 some, 2 all
        LockedRole,
        ExpandedRole,
        ShownRole,
        SelectedRole,   // items ticked below a group or app
        TotalRole,
    };

    explicit PackModel(QObject *parent = nullptr);

    // Fills the list from a scan. noted is the read-only report (§6.6).
    void setContents(const QList<Scanner::Item> &items, const QJsonObject &catalogue,
                     const SystemFacts::Lists &lists, const QString &noted, const QString &home);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void toggle(int row);
    Q_INVOKABLE void setExpanded(int row, bool expanded);  // a group or app row; items ignore it
    // The next row the list shows from row, going by step (1 or -1), or row itself at the end.
    Q_INVOKABLE int nextShown(int row, int step) const;
    // The start of one of Omarchy's files a row stands for, to look at before packing it;
    // empty for every other row.
    Q_INVOKABLE QString preview(int row) const;

    qint64 selectedSize() const;
    int selectedCount() const;
    int itemCount() const { return int(m_entries.size()); }
    int lockedCount() const;
    QStringList tagKinds() const;
    int heldBackCount() const;
    bool encrypted() const { return m_encrypted; }
    void setEncrypted(bool encrypted);

    // What the writer packs, and the files it stores under report/.
    QList<Scanner::Item> selectedItems() const;
    // The groups that have something to pack, in the order they're written: [{group, label}].
    QVariantList packingGroups() const;
    QList<QPair<QString, QByteArray>> report() const;

signals:
    void selectionChanged();
    void encryptedChanged();

private:
    struct Entry {
        Scanner::Item item;
        QStringList tags;
        bool selected = false;
        bool secret = false;
        bool wanted = false;    // ticked by default, once it may be: a settings file that holds a token
        QString detail;         // shown under the label: "Theme made by hand"
        int count = -1;         // a reinstall list's length, shown as "%Ln to reinstall"
        QString neededBy;       // the file that loads this one, which ticks it too
        QString reportName;     // a reinstall list or the notes, stored in report/
        QByteArray reportData;
    };
    struct Row {
        QString kind;
        int depth = 0;
        QString label;
        QString detail;
        int parent = -1;
        int entry = -1;  // for items
        bool expanded = false;
        QList<int> entries;  // every entry below a group or app
    };

    static void lockTokens(Entry *entry);
    // The item as it would be packed now: without the files only an encrypted package may hold.
    Scanner::Item packed(const Entry &entry) const;
    bool selectable(const Entry &entry) const { return !entry.secret || m_encrypted; }
    bool shown(int row) const;
    QString itemDetail(const Row &row) const;
    void select(const QList<int> &entries, bool on);
    void refresh();

    QList<Entry> m_entries;
    QList<QPair<QString, QByteArray>> m_always;  // report files packed whatever is ticked
    QString m_home;
    QJsonObject m_names;  // the catalogue's plain names for paths
    QString contents(const Scanner::Item &item) const;
    QList<Row> m_rows;
    bool m_encrypted = false;
};

import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

Menu {
    id: menu

    Material.theme: theme.darkMode ? Material.Dark : Material.Light
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    property string currentWord: ""
    property int wordStart: 0
    property int wordLength: 0
    property var suggestions: []
    property bool hasMisspelling: false
    property bool hasSelection: false

    signal suggestionPicked(int start, int length, string word)
    signal ignorePicked(string word)
    signal cutPicked()
    signal copyPicked()
    signal pastePicked()
    signal selectAllPicked()
    signal toggleSpellPicked()

    function openAt(px, py, info, selectionActive) {
        hasMisspelling = Boolean(info && info.misspelled)
        currentWord = hasMisspelling ? info.word : ""
        wordStart = hasMisspelling ? info.start : 0
        wordLength = hasMisspelling ? info.length : 0
        suggestions = hasMisspelling && info.suggestions ? info.suggestions : []
        hasSelection = Boolean(selectionActive)
        popup(px, py)
    }

    Instantiator {
        model: menu.hasMisspelling ? menu.suggestions : []
        delegate: MenuItem {
            text: modelData
            onTriggered: menu.suggestionPicked(menu.wordStart, menu.wordLength, modelData)
        }
        onObjectAdded: function(index, obj) { menu.insertItem(index, obj) }
        onObjectRemoved: function(index, obj) { menu.removeItem(obj) }
    }

    MenuItem {
        visible: menu.hasMisspelling && menu.suggestions.length === 0
        height: visible ? implicitHeight : 0
        enabled: false
        text: qsTr("No suggestions")
    }

    MenuItem {
        visible: menu.hasMisspelling
        height: visible ? implicitHeight : 0
        text: qsTr("Ignore word")
        onTriggered: menu.ignorePicked(menu.currentWord)
    }

    MenuSeparator {
        visible: menu.hasMisspelling
        height: visible ? implicitHeight : 0
    }

    MenuItem {
        text: qsTr("Cut")
        enabled: menu.hasSelection
        onTriggered: menu.cutPicked()
    }

    MenuItem {
        text: qsTr("Copy")
        enabled: menu.hasSelection
        onTriggered: menu.copyPicked()
    }

    MenuItem {
        text: qsTr("Paste")
        onTriggered: menu.pastePicked()
    }

    MenuItem {
        text: qsTr("Select All")
        onTriggered: menu.selectAllPicked()
    }

    MenuSeparator {}

    MenuItem {
        text: backend.spellCheckEnabled ? qsTr("Spell check off") : qsTr("Spell check on")
        enabled: backend.spellCheckAvailable
        onTriggered: menu.toggleSpellPicked()
    }
}

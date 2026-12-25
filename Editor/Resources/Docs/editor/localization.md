# Localization

A **string table** holds your game's text in several languages. One row is one key; one column is one language.

## Make a table

1. In the Content Browser, choose **New > String Table**.
2. Double-click it. Type a key such as `menu.play` and press **Add Key**, and type a language code such as `fr` and press **Add Language**.
3. Fill the cells. Every edit is saved at once; there is no undo. Ctrl+Enter starts a new line in a cell.

The first language is the fallback: an empty cell shows its text. `fr-CA` uses the `fr` column when there is no `fr-CA` one. Right-click a language's header to remove it.

## Show the text

Give a UI text, a placeholder or a world **Text** component the key, `menu.play`, as its text. When a string table has that key the game shows the translation; otherwise it shows the text as typed. Text a player types into a text input is never translated.

Choose **Preview language** in the String Table Editor to see it in the viewport.

## Languages in the game

The game starts in **Project Settings > Audio > Game Language**, which dialogue uses too. A script can change it:

```csharp
Localization.Language = "fr";
string line = Localization.Get("shop.coins", coins); // "{0} coins"
```

A **Preview language** picked in the editor is also the one Play starts in; Stop goes back to the project's. The choice is not saved. Save it with your game's data and set it again at start.

## Spreadsheets

A `.lstrings` file is CSV with a `key,en,fr` header, so a translator can edit it in a spreadsheet. Save it as **UTF-8**; semicolons between cells also load, and the editor writes commas. Keys must be unique in a table. Use each key in only one table.

Every table in the project is exported with the game.

The built-in and imported fonts draw Latin, Greek and Cyrillic letters. Chinese, Japanese and Korean are not supported yet. Plural forms are not handled: use separate keys.

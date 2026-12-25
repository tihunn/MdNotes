# MdNotes

Плагин для Notepad++ (x64): заметки Markdown в одном окне, как в Obsidian. Разметка видна только на строке с курсором.

*Notepad++ plugin that edits Markdown notes in a live view: markup is shown only on the line with the caret. The interface is in Russian.*

## Что умеет

- скрывает `#`, `**`, ссылки и HTML-теги вне текущей строки;
- рисует таблицы, картинки, линии и диаграммы mermaid прямо в тексте;
- галочки `- [ ]` ставятся кликом;
- 13 видов выносок `> [!note]` с цветами и значками;
- сворачивает разделы по заголовкам;
- открывает по клику ссылки `[текст](файл.md#раздел)` и `[[Заметка]]`;
- панель слева с файлами `.md` из одной папки;
- Ctrl+V с картинкой сохраняет её рядом с заметкой и вставляет ссылку;
- сохраняет сам: после паузы в наборе, при смене вкладки, уходе из окна и закрытии. Файл, изменённый другой программой, не перезаписывает.

Файл на диске остаётся обычным Markdown: плагин меняет только вид.

## Установка

1. Скачайте `MdNotes.dll` из [Releases](https://github.com/tihunn/MdNotes/releases) или соберите сами (ниже) и закройте Notepad++.
2. Положите её в `C:\Program Files\Notepad++\plugins\MdNotes\`.
3. Для диаграмм положите туда же `mermaid.min.js` из [mermaid](https://github.com/mermaid-js/mermaid) (проверено на 11.16.0). Рисует их установленный Chrome или Edge в фоне, без интернета. Картинки хранятся в `%TEMP%\MdNotes`.
4. По желанию положите `theme\Notes Dark.xml` в `C:\Program Files\Notepad++\themes\` и выберите её в настройках тёмного режима.

Папка заметок выбирается в меню «Плагины → MdNotes».

## Настройки

`%APPDATA%\Notepad++\plugins\config\MdNotes.ini`, кодировка UTF-16 LE. Все строки необязательны:

```ini
[MdNotes]
Root=D:\Notes
Autosave=1
IdleSeconds=5
ImageFolder=images
ImageSearch=D:\Notes\pictures;D:\Notes\old
ImageMaxWidth=700
ImageMaxHeight=420
Font=Segoe UI
FontSize=12
CodeFont=Consolas
Live=1
```

## Сборка

Нужны Visual Studio Build Tools с компонентом C++:

```bat
build.bat
```

Тесты запускаются на отдельном невидимом рабочем столе. Положите в `build` файлы `Scintilla.dll` и `lexilla.dll` (x64) и выполните `build.bat test`.

## Ограничения

- проверялось на Windows 10 и Notepad++ 8.9.9;
- таблицу можно править только в исходном виде;
- нет подсветки кода по языкам и отрисовки формул;
- свёрнутые разделы не запоминаются после перезапуска.

## Лицензия

GPL-3.0 или новее, см. [LICENSE](LICENSE). В `include` лежат заголовки Notepad++ (GPL-3.0 или новее) и Scintilla ([своя лицензия](include/Scintilla-License.txt)). Тема сделана на основе DarkModeDefault из Notepad++.

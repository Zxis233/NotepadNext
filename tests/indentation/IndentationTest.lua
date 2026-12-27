-- From the repository root: lua tests/indentation/IndentationTest.lua
package.path = "src/languages/?.lua"
dofile("src/scripts/init.lua")

-- SetLanguage also writes indexed style properties on the Scintilla editor.
editor = {
    MarginWidthN = {}, StyleFore = {}, StyleBack = {}, StyleBold = {},
    StyleItalic = {}, StyleUnderline = {}, StyleEOLFilled = {},
    KeyWords = {}, Property = {},
}

for _, file in ipairs({ "Makefile", "makefile", "GNUmakefile", "rules.mk", "rules.mak", "rules.MK" }) do
    assert(DetectLanguageFromFileName(file) == "Makefile", file)
end
for _, file in ipairs({ "main.yml", "example.yaml", "Makefile.YAML" }) do
    assert(DetectLanguageFromFileName(file) == "YAML", file)
end
assert(DetectLanguageFromFileName("Makefile.txt") == "Text")
assert(DetectLanguageFromFileName("not-a-makefile") == "Text")
assert(DetectLanguageFromFileName("main.cpp") == "C++")

for name in pairs(languages) do
    editor.UseTabs = name ~= "Makefile"
    SetLanguage(name)
    assert(editor.UseTabs == (name == "Makefile"), name)
end

-- Switching languages must not lose the file's original EditorConfig values.
indent_style, indent_size, skip_tabwidth = "tab", "2", true
editor.TabWidth = 8
SetLanguage("YAML")
assert(not editor.UseTabs and editor.Indent == 2 and editor.TabWidth == 8)
SetLanguage("Text")
assert(editor.UseTabs and editor.Indent == 2 and editor.TabWidth == 8)

indent_style = "space"
SetLanguage("Makefile")
assert(editor.UseTabs and editor.Indent == 0 and editor.TabWidth == 8)
SetLanguage("Python")
assert(not editor.UseTabs and editor.Indent == 2 and editor.TabWidth == 8)

indent_style, indent_size, skip_tabwidth = "", "", false
SetLanguage("Text")
assert(not editor.UseTabs and editor.Indent == 0 and editor.TabWidth == 4)
print("Language indentation tests passed")

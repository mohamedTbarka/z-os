# ZC for VS Code

Colours `.zc` files (the language of Z): comments, strings and their `%d`
placeholders, character literals, the types `I64`, `U8`, `U0`, the keywords,
the functions the kernel provides, and function definitions. Also brackets,
`//` commenting, and a few snippets (`fn`, `for`, `prog`, `keys`, `pr`).

Install: copy or link this folder into the extensions folder of VS Code and
restart it.

    Linux    ln -s "$PWD" ~/.vscode/extensions/z.zc-0.1.0
    Windows  copy the folder to %USERPROFILE%\.vscode\extensions\z.zc-0.1.0

When the kernel gains a function, add its name to `builtins` in
`syntaxes/zc.tmLanguage.json`.

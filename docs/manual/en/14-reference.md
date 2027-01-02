English | [日本語](../ja/14-reference.md)

# 14. Reference

This chapter lists what this source tree has, so that you can look things up: the commands and their options,
the environment variables, the flags, the directives, every built-in predicate and the predicates of each library.
The CHANGELOG lists the changes from 0.6.0 to the latest release, 0.7.0. You do not
need to read this chapter in order.

## Commands

All four commands print the same version line:

<!-- check: versions -->
```console
$ mosa --version
mosa 0.7.0
$ mosac --version
mosa 0.7.0
$ mosatest --version
mosa 0.7.0
$ mosa-mcp --version
mosa 0.7.0
```

### `mosa`

`mosa [file...] [-g goal]... [-t halt] [--heap-max MiB] [-- argument...]` starts Mosa. With no arguments, it shows
the `?-` prompt (chapter 3).

| Argument | What it does |
| --- | --- |
| `file` | Loads the file before anything else, as `consult/1` does (chapter 4). Several files load in the order given. |
| `-g goal` | After the files, runs the goal once and prints its first answer as the prompt does. Several `-g` run in order. With `-t halt`, or when the input of `mosa` is not a terminal, the first one that fails or raises an error stops the rest; at a terminal without `-t halt`, every one runs. |
| `-t halt` | Quits after the `-g` goals instead of showing the prompt. |
| `--heap-max MiB` | The most memory that terms may use, in MiB (default 4096). A query that needs more stops with a message. This wins over `MOSA_HEAP_MAX`. |
| `--version` | Prints `mosa 0.7.0` and quits. |
| `-- argument...` | Everything after `--` is not read as an option: it becomes the flag `argv`, a list of atoms. |

Put a goal in single quotes, so that your shell passes it to `mosa` as one argument:

<!-- check: goal-option -->
```console
$ mosa -g 'X is 6 * 7' -t halt
X = 42.
$ mosa -g 'current_prolog_flag(argv, A)' -t halt -- one two
A = [one,two].
```

When `mosa` ends, its exit status tells your shell how it went (`echo $?` shows it on macOS and Linux). It is 0
after `halt.`, or after `-t halt` when every `-g` goal succeeded. It is 1 when a `-g` goal failed, when a file did
not load, or when the command line is wrong. It is 2 when a goal raised an error that nothing caught, or reached the
memory limit. `halt(N)` ends with N. A file with `initialization(main, main)` (chapter 13) ends with 0, 1 or 2 in
the same way, as `main` succeeds, fails or raises an error.

### `mosac`

`mosac` turns a Prolog program into an executable (chapter 13). Its first argument says what to do:

| Command | What it does |
| --- | --- |
| `mosac build file -o name` | Translates the file, and every file it loads with `use_module/1`, into C++, compiles them and writes the executable `name` (`name.exe` on Windows). Without `-o`, the name is the file name without `.pl`. |
| `mosac run file -- argument...` | Builds as `build` does and runs the program at once, with the words after `--` as its arguments. It leaves no executable in the folder, and ends with the exit status of the program. |
| `mosac dist file -o folder` | Builds as `build` does and packs the executable, `README.txt`, `LICENSE` and `NOTICE` into one archive in the folder (`dist` without `-o`): `name-system-processor.tar.gz`, or `.zip` on Windows (chapter 13). It prints the path of the archive. |
| `mosac emit file -o folder` | Writes only the C++ files and a `CMakeLists.txt` into the folder, for reading or changing them by hand. |
| `mosac emit --library file -o folder` | Translates one library of the folder `lib`. The build of Mosa uses it. |
| `mosac emit --units folder -o folder` | Translates a folder of tests. `mosatest --diff` uses it. |
| `mosac toolchain` | Prints the compiler, CMake and the runtime library that `mosac` would use, or what to install. On Windows, when the path of the runtime library or of `.mosac-cache` has a character outside ASCII, `mosac` does not use CMake, and calls the compiler directly (chapter 13). |
| `mosac --version` | Prints `mosa 0.7.0`. |

`mosac build`, `mosac run` and `mosac dist` take these options:

| Option | What it does |
| --- | --- |
| `-o name` | `build`: the name of the executable. `dist`: the folder for the archive. |
| `--interactive` | `build` and `dist` only: the executable shows the `?-` prompt with your program loaded, instead of running `initialization(main, main)`. |
| `--debug` | Compiles without optimization, and the program prints each clause of your own files as it runs it. The libraries are not traced. |
| `--verbose` | Prints what `mosac` does, and the messages of the compiler when the generated C++ does not compile. |
| `--clean` | Deletes `.mosac-cache` first, so that everything is built again. |
| `--keep` | `run` only: keeps the temporary folder that the program ran from. |
| `--cxx compiler` | Uses this compiler instead of looking for one. `mosac toolchain` takes it too. |
| `--runtime-source` | Builds the runtime library from the source in the package, for a compiler that the package has no runtime library for (chapter 13). |

`mosac` looks for a compiler in this order: `--cxx`, then `MOSA_CXX`, then `CXX`, then the usual names (`clang++` on
macOS, `g++` and then `clang++` on Linux, Visual Studio on Windows). It exits with 0 when it succeeds and with
another status when it does not. A mistake in your program stops `mosac build` with its line and column, as in
`mosa`.

### `mosatest`

`mosatest` runs tests. The first line below is for tests of your own, and the last one checks the examples of this
manual. The others are tools for the developers of Mosa.

| Command | What it does |
| --- | --- |
| `mosatest file` | Loads the facts `test(Name, Goal, Expected)` of the file and runs each goal. `Expected` is `true`, `fail`, `error(Formal)`, `ball(Ball)` or `solutions(List)`, where `List` gives every solution in order, closed by `[]`, each solution as `Name = Value` pairs joined by `,`; any other form fails the test. `error(Formal)` wants a thrown `error(F, _)` whose `F` is an instance of `Formal`; `ball(Ball)` wants any thrown term that is an instance of `Ball`. Prints each goal that does not do what is expected, and ends with 1 if there is one. A folder runs each of its `.pl` files. A file with no tests, and a folder with no `.pl` files, also end with 1. |
| `mosatest --suite folder --report file` | Runs the conformance suite of the source tree and reports two columns: the ISO column, and the library column for the library predicates Mosa provides outside ISO. It writes the report to the file and the badge data of each column beside it: for the bundled suite, `docs/conformance.json` (the ISO column) and `docs/conformance-library.json` (the library column). A report file ending in `.json` is refused, because it would be the ISO column's badge. |
| `mosatest --diff folder --report file` | Runs each test with `mosa` and with `mosac`, and compares the two. A report file ending in `.md` is refused, because the table is written beside it under that name. |
| `mosatest --bench file --count n` | Times a program with `mosa` and with `mosac`. |
| `mosatest --roundtrip file` | Writes each term and reads it back. An empty file or one containing only comments fails. In ordinary source files, the checker applies direct operator, reader flag and character conversion declarations without running goals or loading modules. |
| `mosatest --manual folder` | Runs the examples of this manual. The folder holds `en` and `ja`, as `docs/manual` of the package does. `--work folder` names where the examples run, `--mosa path` the `mosa` to check, and `--all-tables` requires every table of predicates. |

### `mosa-mcp`

`mosa-mcp [--heap-max MiB] [--max-steps N] [--allow-dir DIR]... [--version] [--help]` starts the MCP (Model Context Protocol) server. It speaks newline-delimited JSON-RPC 2.0 over standard input and output, running every tool call statelessly on a fresh sandboxed `Machine`.

| Option | What it does |
| --- | --- |
| `--heap-max MiB` | The most memory each call may use, in MiB (default 64). Also caps the per-call `heap_max_mib` argument. |
| `--max-steps N` | Default maximum inference steps per call (1 to 10000000, default 100000). |
| `--allow-dir DIR` | Allow `kb_file` and file loads inside `DIR` (repeatable). Without it, file reads outside the standard library are disabled. |
| `--version` | Prints `mosa 0.7.0` and quits. |
| `--help` / `-h` | Prints usage and quits. |

It exposes four tools:

| Tool | What it does |
| --- | --- |
| `check_kb` | Validates a knowledge base for syntax errors, singleton variables (including Japanese `_変数` names), undefined calls, and undefined exports. |
| `reason` | Proves a query deterministically and returns bindings, `false`, and exact derivation proof trees (`facts_used`, `rules_used`). |
| `diagnose` | Explains why a query succeeded (`why`) or failed (`why_not` / `what_needs`: missing facts, undefined predicates, blocking negations). |
| `what_if` | Runs counterfactual reasoning by comparing a baseline KB against temporary changes (`add_clauses`, `remove_clauses`, `remove_predicates`, `replace_clauses`). |

Inside the sandbox, file operations via `open/3,4` and reads outside allowed directories and standard libraries are disabled. Prolog standard output and standard error are captured into the response's `stdout` and `stderr` fields so the JSON-RPC stream is never corrupted. It exits with 0 on EOF, 1 on invalid command-line arguments, and 2 if the server hits its heap limit.

## Environment variables

An environment variable is a setting that your shell passes to each program it starts (chapter 11 sets `LANG`).

| Variable | Read by | What it does |
| --- | --- | --- |
| `LANG` | all | The language of messages: Japanese when the value starts with `ja`, English otherwise. When it is not set or empty, Mosa on Windows follows the Windows display language, and Mosa on macOS and Linux uses English (chapter 11). |
| `MOSA_HEAP_MAX` | `mosa`, executables of `mosac` | The memory limit in MiB, as `--heap-max`. A value that is not a whole number is ignored with a warning. |
| `MOSA_LIB` | `mosa`, `mosac`, `mosa-mcp` | A folder that `library(Name)` looks in before the folder `lib` beside the program (chapter 12). |
| `MOSA_CXX` | `mosac` | The C++ compiler to use, when `--cxx` is not given. |
| `CXX` | `mosac` | The C++ compiler to use, when neither `--cxx` nor `MOSA_CXX` is given. |
| `MOSA_NO_CMAKE` | `mosac` | With `1`, `mosac` calls the compiler itself even when CMake is installed. |
| `MOSA_WERROR` | `mosac` | With `1`, a warning of the compiler on the generated C++ counts as an error. Mosa's own tests set it. |
| `MOSA_GC_STRESS` | `mosa`, `mosa-mcp`, executables of `mosac` | For testing Mosa only: with a number N, memory is collected every N steps, which makes programs much slower. |
| `MOSA_TRANSCRIPT` | `mosa` | For testing Mosa only: with `1`, `mosa` reads input that is not typed at a terminal as if it were, and shows each line it reads. `mosatest --manual` sets it. |

## Flags

A flag is a setting of Mosa, read with `current_prolog_flag/2` and changed with `set_prolog_flag/2`. A flag set at
the prompt lasts until you change it or quit:

<!-- check: flags -->
```text
?- current_prolog_flag(double_quotes, X).
X = codes.
?- set_prolog_flag(double_quotes, atom).
true.
?- X = "abc".
X = abc.
```

A flag whose "Other values" says "none" cannot be changed.

| Flag | Value at start | Other values | What it means |
| --- | --- | --- | --- |
| `bounded` | `false` | none | Integers have no smallest or largest value; only the memory limit (`--heap-max`) stops a result. |
| `max_integer` | `9223372036854775807` | none | The largest 64-bit integer. Larger integers exist and a result beyond it stays exact. |
| `min_integer` | `-9223372036854775808` | none | The smallest 64-bit integer. Smaller integers exist too. |
| `integer_rounding_function` | `toward_zero` | none | How `//` rounds: `-7 // 2` is `-3`. |
| `max_arity` | `1024` | none | The most arguments that a compound term can have. |
| `double_quotes` | `codes` | `chars`, `atom` | What `"abc"` reads as: a list of character codes, a list of characters or an atom. |
| `unknown` | `error` | `fail` | What a call of an undefined predicate does: raise `existence_error` or fail. |
| `char_conversion` | `off` | `on` | Whether `char_conversion/2` changes characters as terms are read. |
| `debug` | `off` | `on` | ISO asks for this flag. Setting it to `on` does what `debug/0` does, and `off` what `nodebug/0` does. |
| `encoding` | `'UTF-8'` | none | Text is UTF-8. |
| `invalid_utf8` | `error` | `replace` | What reading bytes that are not UTF-8 does: raise `representation_error(character)`, or read U+FFFD instead. |
| `japanese_punctuation` | `false` | `true` | Whether full-width punctuation is read as half-width (chapter 11). |
| `message_language` | from `LANG` (on Windows without `LANG`, from the display language) | `ja`, `en` | The language of messages (chapter 11). |
| `float_overflow` | `error` | none | A float result too large raises `evaluation_error(float_overflow)`. |
| `float_zero_div` | `error` | none | A float divided by zero raises `evaluation_error(zero_divisor)`. |
| `float_undefined` | `error` | none | A float result that does not exist, as for `log(0)`, raises `evaluation_error(undefined)`. |
| `dialect` | `mosa` | none | The name of this Prolog system. |
| `version` | `700` | none | The version as one integer: 0.7.0. |
| `version_data` | `mosa(0,7,0,[])` | none | The version as a term. |
| `argv` | `[]` | none | The words after `--` on the command line of `mosa`, or after the name of an executable. |
| `trace_gc` | `false` | `true` | With `true`, Mosa prints a line each time it collects memory. |
| `iso` | `true` | none | The core semantics follow ISO. The deviations are off by default or appear only after an explicit import. There is no separate strict-conformance mode. |

The flags from `bounded` to `debug` are those of ISO clause 7.11, and the others are Mosa's. In a file,
`double_quotes` and `japanese_punctuation` set by a directive last to the end of that file.

## Directives

A directive is a line `:- Goal.` in a file, run while the file loads. Most of these are not predicates and work only
in a file, not at the `?-` prompt; `consult/1`, `op/3`, `char_conversion/2` and `set_prolog_flag/2` are built-in
predicates too. `use_module/1`, `use_module/2` and `ensure_loaded/1` can also be called as goals, at the prompt too:
a goal opens a relative name from the current folder, not from the folder of the file being loaded, and imports into
the module of the goal. `dynamic/1`, `discontiguous/1`, `multifile/1`, `op/3`, `char_conversion/2`,
`initialization/1`, `include/1`, `ensure_loaded/1` and `set_prolog_flag/2` are the directives of ISO clause 7.4.2.

| Directive | What it does |
| --- | --- |
| `module/2` | `:- module(Name, Exports).` as the first line makes the file the module `Name`, which exports the predicates in the list (chapter 12). |
| `use_module/1` | `:- use_module(File).` loads a module once and imports all that it exports. `File` is `library(Name)` or a file of your own (chapter 12). |
| `use_module/2` | `:- use_module(File, Imports).` imports only the predicates in the list. `Name/Arity as New` gives one a new name, and `except(List)` imports all but those. |
| `reexport/1` | `:- reexport(File).` loads and imports a module as `use_module/1` does, and adds all that it imports to the exports of the module being loaded. |
| `reexport/2` | `:- reexport(File, Imports).` imports as `use_module/2` does and exports what it imports. A predicate given a new name with `as` is exported under that name. |
| `export/1` | `:- export(Name/Arity).` adds a predicate to the exports of the module. |
| `ensure_loaded/1` | `:- ensure_loaded(File).` puts the clauses of the file here, unless it was already loaded. |
| `include/1` | `:- include(File).` puts the clauses of the file here, each time. |
| `consult/1` | `:- consult(File).` loads the file, as at the prompt. `:- [File1, File2].` loads several. |
| `initialization/1` | `:- initialization(Goal).` runs the goal once, after the file has loaded. |
| `initialization/2` | `:- initialization(main, main).` runs `main` after loading and then ends the program (chapter 13). |
| `dynamic/1` | `:- dynamic(Name/Arity).` lets `assertz/1`, `retract/1` and the others change the predicate. `Name//Arity` names a non-terminal (`Name/(Arity+2)`). |
| `discontiguous/1` | `:- discontiguous(Name/Arity).` allows the clauses of the predicate to be apart in the file. |
| `multifile/1` | `:- multifile(Name/Arity).` allows clauses of the predicate in several files. |
| `meta_predicate/1` | `:- meta_predicate(Spec).` marks which arguments of a predicate are goals, so that they run in the module of the caller. |
| `op/3` | `:- op(Priority, Type, Name).` defines an operator for the rest of the file. |
| `char_conversion/2` | `:- char_conversion(A, B).` reads the character A as B, when the flag `char_conversion` is `on`. |
| `set_prolog_flag/2` | `:- set_prolog_flag(Flag, Value).` sets a flag. |
| `if/1` | `:- if(Goal).` opens a conditional block. When `Goal` succeeds, the lines after it are read, and otherwise they are skipped up to the next `elif`, `else` or `endif` of the block. `Goal` runs once, as any other directive does. |
| `elif/1` | `:- elif(Goal).` reads the lines after it when no earlier branch of the block was read and `Goal` succeeds. When an earlier branch was read, `Goal` is not called. |
| `else/0` | `:- else.` reads the lines after it when no earlier branch of the block was read. |
| `endif/0` | `:- endif.` closes the block. Each `if` is closed by an `endif` in the same file. |

A skipped part is still read term by term, so that each `if` and `endif` in it pairs up, but none of its directives
runs and none of its clauses is added. A syntax error in a skipped part is passed over without a message, so a branch
can hold the syntax of another Prolog system; a syntax error in a part that is read stops the load, as anywhere else.
An `elif`, `else` or `endif` with no open `if`, an `elif` after `else`, a second `else`, and an `if` still open at the
end of the file stop the load, also inside a skipped part. If `Goal` fails, the branch is skipped; if it raises an
error, the file does not load. These four directives are not in ISO and are not predicates: `?- if(true).` at the
prompt raises `existence_error(procedure, if/1)`. `mosac build` runs the conditions too (chapter 13).

Any other `:- Goal.` runs the goal once at that point of the file. If it fails or raises an error, the file does not
load.

## Built-in predicates

The built-in predicates work in every module, with no `use_module`. The tables below list all of them. The column
ISO gives the clause of ISO/IEC 13211-1, the standard that defines Prolog, or of its part 2 on modules
(13211-2). A dash means that the predicate is not in ISO. `Name/Arity` names a predicate by its name and its number
of arguments.

### Control

These run goals and choose between them (chapters 8 and 9). Part 2 of the standard does not list `:/2` among its
built-in predicates; the row gives 6.5.2, the clause that turns a module-qualified term into a goal.

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `true/0` | 7.8.1 | Succeeds. |
| `fail/0` | 7.8.2 | Fails. |
| `false/0` | 8.15.5 | Fails, as `fail` does. |
| `!/0` | 7.8.4 | The cut: removes the other choices of the clause and of the goals before it in the clause. |
| `','/2` | 7.8.5 | `(A, B)`: A, then B. |
| `;/2` | 7.8.6, 7.8.8 | `(A ; B)`: A, or else B. `(C -> T ; E)`: T if C succeeds, else E. |
| `->/2` | 7.8.7 | `(C -> T)`: T after the first answer of C; fails if C fails. |
| `*->/2` | — | `(C *-> T ; E)`: T after each answer of C, or E if C has none. |
| `if/3` | — | `if(C, T, E)`: as `(C *-> T ; E)`. |
| `\+/1` | 8.15.1 | `\+ G`: succeeds when G has no answer, and binds nothing. |
| `call/1` | 7.8.3 | `call(G)`: runs the goal G. A cut inside G stays inside. |
| `call/2` | 8.15.4 | `call(G, A)`: adds A as the last argument of G, then runs it. |
| `call/3` | 8.15.4 | The same with two more arguments. |
| `call/4` | 8.15.4 | The same with three more arguments. |
| `call/5` | 8.15.4 | The same with four more arguments. |
| `call/6` | 8.15.4 | The same with five more arguments. |
| `call/7` | 8.15.4 | The same with six more arguments. |
| `call/8` | 8.15.4 | The same with seven more arguments. |
| `once/1` | 8.15.2 | `once(G)`: the first answer of G only. |
| `repeat/0` | 8.15.3 | Succeeds again each time Prolog backtracks into it. |
| `forall/2` | — | `forall(C, A)`: succeeds when A succeeds for every answer of C. |
| `phrase/2` | 13211-3 | `phrase(G, L)`: the grammar body G reads the whole list L. |
| `phrase/3` | 13211-3 | `phrase(G, L, R)`: G reads the start of L and leaves R. |
| `catch/3` | 7.8.9 | `catch(G, Catcher, Recovery)`: runs G, and runs Recovery if G raises an error that unifies with Catcher. |
| `throw/1` | 7.8.10 | Raises the term as an exception. |
| `setup_call_cleanup/3` | — | `setup_call_cleanup(S, G, C)`: runs S once, then G, then C once when G is done: after its last answer, a failure, an error or a cut. |
| `:/2` | 13211-2 6.5.2 | `M:G`: runs G in the module M (chapter 12). |

### Unification and comparison

These unify terms (chapter 5), compare them in the standard order of terms (variables first, then numbers, atoms
and compound terms) and sort them. Cyclic terms are compared node by node, depth first; when two of them go on equal
forever that way, the shallowest difference, then the leftmost, decides.

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `=/2` | 8.2.1 | Unifies two terms. |
| `\=/2` | 8.2.3 | Succeeds when the two terms do not unify. |
| `unify_with_occurs_check/2` | 8.2.2 | Unifies, but fails where `=` would make a term that holds itself, as in `X = f(X)`. |
| `subsumes_term/2` | 8.2.4 | Succeeds when the second term is an instance of the first: unifying them leaves the second term unchanged. It binds nothing. |
| `==/2` | 8.4.1 | The two terms are the same, without binding anything. |
| `\==/2` | 8.4.1 | The two terms are not the same. |
| `@</2` | 8.4.1 | The first term comes before the second in the standard order. |
| `@=</2` | 8.4.1 | Before, or the same. |
| `@>/2` | 8.4.1 | After. |
| `@>=/2` | 8.4.1 | After, or the same. |
| `compare/3` | 8.4.2 | `compare(Order, A, B)`: Order is `<`, `=` or `>`, as A comes before B, is the same, or comes after. |
| `sort/2` | 8.4.3 | Sorts a list in the standard order and removes duplicates. |
| `sort/4` | — | `sort(Key, Order, List, Sorted)`: sorts on argument Key of each element (0 for the whole element), with Order one of `@<`, `@=<`, `@>`, `@>=`. `@<` and `@>` remove elements with equal keys. |
| `keysort/2` | 8.4.4 | Sorts a list of pairs `Key-Value` by key, and keeps pairs with equal keys in their order. |

### Types

These check what kind of term the argument is now. None of them binds anything.

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `var/1` | 8.3.1 | A variable without a value. |
| `nonvar/1` | 8.3.7 | Not a variable without a value. |
| `atom/1` | 8.3.2 | An atom. |
| `integer/1` | 8.3.3 | An integer. |
| `float/1` | 8.3.4 | A floating-point number. |
| `number/1` | 8.3.8 | An integer or a float. |
| `atomic/1` | 8.3.5 | An atom or a number. |
| `compound/1` | 8.3.6 | A compound term, such as `f(a)` or `[a]`. |
| `callable/1` | 8.3.9 | An atom or a compound term: something that can run as a goal. |
| `ground/1` | 8.3.10 | A term with no variable without a value inside. |
| `acyclic_term/1` | 8.3.11 | A term with no part that contains itself. |
| `is_list/1` | — | A list that ends in `[]`. |

### Terms

These take terms apart and build them.

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `functor/3` | 8.5.1 | `functor(T, Name, Arity)`: the name and the number of arguments of T, or a new T with new variables as arguments. |
| `arg/3` | 8.5.2 | `arg(N, T, A)`: A is argument N of T, counting from 1. |
| `=../2` | 8.5.3 | `T =.. L`: L is the name of T followed by its arguments, as in `f(a, b) =.. [f, a, b]`. |
| `copy_term/2` | 8.5.4 | A copy of a term, with new variables. |
| `term_variables/2` | 8.5.5 | The list of the variables of a term, from left to right, each once. |
| `numbervars/3` | — | `numbervars(T, Start, End)`: binds the variables of T to `'$VAR'(Start)`, `'$VAR'(Start+1)` and so on, which `write/1` shows as `A`, `B`, …. End is Start plus the number of variables. An End that is neither an integer nor a variable raises `type_error(integer, End)`. |
| `length/2` | — | `length(L, N)`: N is the number of elements of L. With L unbound, makes a list of N new variables (chapter 7). |

### Arithmetic

`is/2` evaluates an arithmetic expression, and the comparisons evaluate both sides (chapter 6).

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `is/2` | 8.6.1 | `X is E`: evaluates E and unifies X with its value. |
| `=:=/2` | 8.7.1 | The two values are equal. |
| `=\=/2` | 8.7.1 | The two values are not equal. |
| `</2` | 8.7.1 | The first value is less than the second. |
| `=</2` | 8.7.1 | Less than or equal. |
| `>/2` | 8.7.1 | Greater than. |
| `>=/2` | 8.7.1 | Greater than or equal. |

### Atoms and text

These work on the characters of atoms and numbers. A character is one Unicode scalar value (chapter 11).

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `atom_length/2` | 8.16.1 | The number of characters of an atom. |
| `atom_concat/3` | 8.16.2 | `atom_concat(A, B, AB)`: AB is A followed by B. With AB alone given, gives each way to split it. |
| `sub_atom/5` | 8.16.3 | `sub_atom(Atom, Before, Length, After, Sub)`: Sub is the part of Atom of Length characters, with Before characters before it and After after it. |
| `atom_chars/2` | 8.16.4 | Between an atom and the list of its characters. |
| `atom_codes/2` | 8.16.5 | Between an atom and the list of its character codes. |
| `char_code/2` | 8.16.6 | Between a character and its code. |
| `number_chars/2` | 8.16.7 | Between a number and the list of the characters that write it. |
| `number_codes/2` | 8.16.8 | Between a number and the list of the character codes that write it. |
| `atom_number/2` | — | Between an atom such as `'42'` and the number that it writes. |
| `term_to_atom/2` | — | Between a term and an atom that holds the term as text. |

### Clauses and modules

These look at the clauses of predicates and change them, and look at modules.

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `asserta/1` | 8.9.1 | Adds a clause before the other clauses of its predicate. |
| `assertz/1` | 8.9.2 | Adds a clause after the other clauses of its predicate. |
| `retract/1` | 8.9.3 | Removes the first clause that unifies with the argument. |
| `retractall/1` | 8.9.5 | `retractall(Head)`: removes every clause whose head unifies with Head. |
| `abolish/1` | 8.9.4 | `abolish(Name/Arity)`: removes a dynamic predicate and all its clauses. |
| `clause/2` | 8.8.1 | `clause(Head, Body)`: a clause of a predicate of your program, whether it was loaded from a file or added with `assertz`. A built-in predicate raises a `permission_error`. |
| `current_predicate/1` | 8.8.2 | `current_predicate(Name/Arity)`: a predicate of your program that has clauses or is dynamic (declared with `dynamic`, or created by `assertz`/`asserta`). Built-in predicates are not listed. |
| `predicate_property/2` | 13211-2 7.2.2 | `predicate_property(Head, P)`: P is a property of the predicate, such as `built_in`, `dynamic` or `exported`. |
| `current_module/1` | 13211-2 7.2.1 | A module that exists. |
| `consult/1` | — | Loads a file (chapter 4). The name needs its `.pl`. |
| `use_module/1` | — | `use_module(File)`: as the directive, loads a module once and imports all that it exports, into the module of the goal (chapter 12). If the load fails, Mosa writes the reason and the goal fails. |
| `use_module/2` | — | `use_module(File, Imports)`: as the directive, imports only the predicates in the list. |
| `ensure_loaded/1` | — | `ensure_loaded(File)`: as the directive, loads the file unless it was already loaded. |
| `strip_module/3` | — | `strip_module(Term, M, Plain)`: takes the leading `M:` off Term while M is an atom. M is the innermost such module, or the module of the goal when Term has none, and Plain is the rest: `strip_module(a:b:f(x), M, P)` gives `M = b, P = f(x)`. |
| `context_module/1` | — | `context_module(M)`: M is the module of the goal: `user` at the prompt, `m` in a clause of module `m`, and the caller's module in a goal passed as a `meta_predicate` argument. |
| `module_property/2` | — | `module_property(M, P)`: P is a property of a module made by `module/2`: `file(F)`, the file it was loaded from (in an executable built by `mosac`, the file's embed key resolved against the working directory, one of the known limits in the [CHANGELOG](../../../CHANGELOG.md)); `exports(L)`, the `Name/Arity` of the predicates it exports, re-exported ones included, in the order they were exported; and `exported_operators(L)`, a list of `op(P, T, N)`, when it exports operators. `user` and `system` have no properties. |
| `import/1` | — | `import(M:Name/Arity)`: imports one predicate that M exports into the module of the goal, as one item of the list of `use_module/2` does. It does not take `as`. Without `M:` the module of the goal imports from itself, so nothing changes, and `M1:M2:Name/Arity` imports from the inner `M2`. |

### All solutions

These collect the answers of a goal in a list (chapter 8).

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `findall/3` | 8.10.1 | `findall(T, G, L)`: L is the list of T for every answer of G, or `[]`. |
| `findall/4` | — | `findall(T, G, L, Tail)`: as `findall/3`, with the list ending in Tail instead of `[]`. |
| `bagof/3` | 8.10.2 | As `findall/3`, but fails when G has no answer, and gives one list for each value of the other variables of G. |
| `setof/3` | 8.10.3 | As `bagof/3`, with each list sorted and without duplicates. |

### Streams

A stream is where text is read from or written to: a file, the terminal or memory (chapter 10). The predicates with
a stream argument take a stream, or an alias such as `user_input`, `user_output` or `user_error`.

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `open/3` | 8.11.5 | `open(File, Mode, S)`: opens a file to `read`, `write` or `append`, and gives the stream S. |
| `open/4` | 8.11.5 | As `open/3`, with a list of options such as `type(binary)`, `alias(Name)`, `encoding('UTF-8')` (also `utf8`, `'utf-8'`), or `bom(true)` / `bom(false)` (text read defaults to `true`, write to `false`). |
| `open_string/2` | — | `open_string(Text, S)`: a stream that reads from the atom or the list of codes Text. |
| `close/1` | 8.11.6 | Closes a stream. |
| `close/2` | 8.11.6 | As `close/1`, with a list of options: `force(true)` closes even after an error. |
| `flush_output/0` | 8.11.7 | Writes out what waits in the buffer of the current output. |
| `flush_output/1` | 8.11.7 | The same for a stream. |
| `current_input/1` | 8.11.1 | The current input stream. |
| `current_output/1` | 8.11.2 | The current output stream. |
| `set_input/1` | 8.11.3 | Makes a stream the current input. |
| `set_output/1` | 8.11.4 | Makes a stream the current output. |
| `stream_property/2` | 8.11.8 | `stream_property(S, P)`: P is a property of the open stream S, such as `file_name(F)`, `alias(A)`, `encoding('UTF-8')` (text streams), or `bom(true)` / `bom(false)` (text file streams). |
| `at_end_of_stream/0` | 8.11.8 | The current input has nothing more to read. |
| `at_end_of_stream/1` | 8.11.8 | The same for a stream. |
| `set_stream_position/2` | 8.11.9 | Moves a stream to a position that `stream_property/2` gave as `position(P)`. |
| `with_output_to/2` | — | `with_output_to(atom(A), G)`: runs G once, and A is the atom of what G wrote. `codes(C)` gives a list of codes. |

### Characters and bytes

These read and write one character or one byte. Each predicate with one argument fewer uses the current input or
output.

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `get_char/1` | 8.12.1 | Reads the next character, or `end_of_file` at the end. |
| `get_char/2` | 8.12.1 | The same from a stream. |
| `get_code/1` | 8.12.1 | Reads the code of the next character, or -1 at the end. |
| `get_code/2` | 8.12.1 | The same from a stream. |
| `peek_char/1` | 8.12.2 | As `get_char/1`, but the character stays to be read. |
| `peek_char/2` | 8.12.2 | The same from a stream. |
| `peek_code/1` | 8.12.2 | As `get_code/1`, but the character stays to be read. |
| `peek_code/2` | 8.12.2 | The same from a stream. |
| `put_char/1` | 8.12.3 | Writes a character. |
| `put_char/2` | 8.12.3 | The same on a stream. |
| `put_code/1` | 8.12.3 | Writes the character of a code. |
| `put_code/2` | 8.12.3 | The same on a stream. |
| `nl/0` | 8.12.3 | Ends the line. |
| `nl/1` | 8.12.3 | The same on a stream. |
| `tab/1` | — | `tab(N)`: writes N spaces. |
| `tab/2` | — | The same on a stream. |
| `get_byte/1` | 8.13.1 | Reads the next byte (0 to 255) of a binary stream, or -1 at the end. |
| `get_byte/2` | 8.13.1 | The same from a stream. |
| `peek_byte/1` | 8.13.2 | As `get_byte/1`, but the byte stays to be read. |
| `peek_byte/2` | 8.13.2 | The same from a stream. |
| `put_byte/1` | 8.13.3 | Writes a byte. |
| `put_byte/2` | 8.13.3 | The same on a stream. |

### Reading and writing terms

These read and write whole terms, and define operators (chapter 10).

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `read_term/2` | 8.14.1 | `read_term(T, Options)`: reads a term that ends with a period, with options such as `variable_names(V)`. |
| `read_term/3` | 8.14.1 | The same from a stream. |
| `read/1` | 8.14.1 | Reads a term, or `end_of_file` at the end. |
| `read/2` | 8.14.1 | The same from a stream. |
| `write_term/2` | 8.14.2 | `write_term(T, Options)`: writes a term, with options such as `quoted(true)`. `max_depth(N)` writes a term below depth `N` as `...`; `0` is no limit (not in the standard). With `quoted(true)` and a depth, the atom `'...'` is written quoted. |
| `write_term/3` | 8.14.2 | The same on a stream. |
| `write/1` | 8.14.2 | Writes a term as text. |
| `write/2` | 8.14.2 | The same on a stream. |
| `writeq/1` | 8.14.2 | Writes a term with quotes where `read/1` needs them to read it back. |
| `writeq/2` | 8.14.2 | The same on a stream. |
| `write_canonical/1` | 8.14.2 | Writes a term with quotes and without operators. |
| `write_canonical/2` | 8.14.2 | The same on a stream. |
| `print/1` | — | Writes a term as `write/1` does, or with `portray/1` when your program defines it. |
| `print/2` | — | The same on a stream. |
| `op/3` | 8.14.3 | `op(Priority, Type, Name)`: defines an operator, such as `op(700, xfx, is_in)`. |
| `current_op/3` | 8.14.4 | `current_op(Priority, Type, Name)`: an operator that is defined. |
| `char_conversion/2` | 8.14.5 | `char_conversion(A, B)`: reads the character A as B, when the flag `char_conversion` is `on`. |
| `current_char_conversion/2` | 8.14.6 | A conversion that `char_conversion/2` set. |

### Flags and the system

These read and set flags, end Mosa, and look at memory and time.

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `current_prolog_flag/2` | 8.17.2 | `current_prolog_flag(Flag, Value)`: the value of a flag. |
| `set_prolog_flag/2` | 8.17.1 | Sets a flag that can change. |
| `halt/0` | 8.17.3 | Ends Mosa, with exit status 0. |
| `halt/1` | 8.17.4 | `halt(N)`: ends Mosa, with exit status N. An N outside -2147483648 to 2147483647 (a C++ `int`) raises `representation_error(max_integer)`, or `representation_error(min_integer)` when N is negative. |
| `nb_setval/2` | — | `nb_setval(Key, Value)`: keeps a copy of Value under the atom Key. Backtracking does not undo it. |
| `nb_getval/2` | — | `nb_getval(Key, Value)`: a copy of what `nb_setval/2` keeps under Key. |
| `garbage_collect/0` | — | Frees now the memory of terms that are no longer used. |
| `statistics/2` | — | `statistics(Key, Value)`: numbers on time (`runtime`, `walltime`, `cputime`), memory (`heap`) and its collection (`garbage_collection`). |

### Debugging

These turn the debugger on and off and choose what it stops at. Chapter 15 shows how to use them. In `mosa`, a
goal that runs while the debugger is on writes a line at each port, and at a port where it stops it reads one line
from you. While it leaps, only the ports of the predicates with spy points are written. In a program that `mosac`
built, they only keep the state, and no port line appears.
These names, such as `trace`, are built-in predicates, so a file of your own cannot
define a predicate with the same name and arity (`permission_error(modify, static_procedure, debug/0)`).

<!-- predicates: system -->
| Predicate | ISO | What it does |
| --- | --- | --- |
| `trace/0` | — | Turns the debugger on and makes it show every port; it stops at the ports that `leash/1` chooses (all five by default). |
| `notrace/0` | — | Stops showing every port: the debugger leaps. It does not turn the debugger off, so it still stops at spy points. |
| `debug/0` | — | Turns the debugger on. It stops only at spy points. The flag `debug` becomes `on`. |
| `nodebug/0` | — | Turns the debugger off. The spy points stay. The flag `debug` becomes `off`. |
| `spy/1` | — | `spy(Spec)`: puts a spy point on a predicate and turns the debugger on. Spec is `Name/Arity`, `Module:Name/Arity`, a `Name` alone (every predicate of that name that the context module can see) or a list of these. A `Name/Arity` (or `Module:Name/Arity` with a module that exists) may name a predicate that is not defined yet; a bare `Name` reaches only predicates that already exist. A goal that has no ports (a control construct, `call/1` to `call/8`, `true`, the debugger's own predicates, a predicate whose name starts with `$`) gets no spy point, and `spy/1` says so; when it sets none at all, the debugger stays as it was. |
| `nospy/1` | — | `nospy(Spec)`: takes off the spy points that `spy(Spec)` puts. A bare `Name` takes off every spy point of that name that the context module can see, also one on a predicate that is not defined; one placed as `Module:Name/Arity` on a predicate the context module does not see stays (take it off with that form). |
| `nospyall/0` | — | Takes off every spy point. |
| `leash/1` | — | `leash(Ports)`: chooses the ports where the debugger stops. Ports is `all`, `none`, `call`, `exit`, `redo`, `fail`, `exception`, `+Port` or a bare port name (add that port to the set), `-Port` (remove it) or a list of these, applied from the left. `all` and `none` fill or empty the set. To stop at exactly some ports, start from `none`, as in `leash([none, call, fail])`. The default is all five. |
| `debugging/0` | — | Writes the state of the debugger, its spy points and the ports it stops at, to `user_error`. Each predicate is written as `writeq/1` writes the term `Name/Arity` as an argument, so an operator name is in brackets (`(=)/2`), a name is quoted (`'a, b'/1`) and the text can be pasted into `nospy/1` even after `op/3` changes `/`, and a predicate that `user` would not reach by `Name/Arity` is shown as `Module:Name/Arity`; the notices of `spy/1` and `nospy/1` write them in the same way. |

#### Commands at a port

At a port where the debugger stops, `mosa` reads one line, and the first character that is not a space is the command:

| You type | What it does |
| --- | --- |
| Enter, `c` | creep: go on to the next port that is shown, and stop there. |
| `s` | skip: at Call and Redo, run until the next port of the same call. At the other ports it is creep. |
| `l` | leap: run until a port of a predicate with a spy point. |
| `f` | fail: make the call fail. Its Fail port is shown; at an exception port the call fails without a Fail port. At a Fail port it is creep. |
| `r` | retry: go back to the Call port of the call and undo its bindings. Side effects are not undone. At a Call port it is creep. |
| `a` | abort: stop the query and return to the prompt. `catch/3` cannot catch it. The cleanups of `setup_call_cleanup/3` that it leaves run first, with no ports; as with an exception, each sees the bindings of its Setup but not those of its Goal; their failures and errors are dropped, and a `nodebug/0` or `trace/0` in them does not change the debugger after the abort. |
| `n` | nodebug: turn the debugger off and go on. Also what the end of the input does. |
| `g` | write the open calls, innermost first, with their depth, and ask again. |
| `w` | write the goal (at an exception port, also the thrown term) with no depth limit, and ask again. |
| `+`, `-` | put a spy point on the predicate of this call, or take it off, and ask again. |
| `h`, `?` | write the list of commands, and ask again. |
| anything else | write "Unknown command" and a hint to type `h`, and ask again. |

The prompt is `[trace] ?- ` while the debugger creeps, `[debug] ?- ` while it leaps or skips, and `?- ` when it is off.
A port line is the port name, the depth, and the goal written like `writeq` with the depth limit 10, as in
` Call: (2) len([],_G1) ? `. At an exception port the thrown term follows the goal, as in ` Exception: (1) boom e ? `. It ends with `? ` where the debugger stops. The lines go to `user_error`.

## Libraries

A library is loaded with `:- use_module(library(Name)).` in a file (chapter 12). None of these predicates is in ISO.

### `library(lists)`

<!-- predicates: lists -->
| Predicate | What it does |
| --- | --- |
| `append/3` | `append(A, B, AB)`: AB is the list A followed by B. With AB alone given, gives each way to split it. |
| `member/2` | `member(X, L)`: X is an element of L, one answer for each element. |
| `memberchk/2` | As `member/2`, with the first element that unifies only. |
| `length/2` | The built-in `length/2`, exported again. |
| `nth0/3` | `nth0(I, L, X)`: X is element I of L, counting from 0. |
| `nth1/3` | `nth1(I, L, X)`: the same, counting from 1. |
| `last/2` | `last(L, X)`: X is the last element of L. |
| `reverse/2` | The list in the reverse order. |
| `msort/2` | Sorts a list in the standard order, and keeps duplicates. |
| `sum_list/2` | The sum of a list of numbers. |
| `max_list/2` | The largest of a list of numbers. |
| `list_to_set/2` | The list without the elements that are the same (`==`) as an earlier one. |

### `library(apply)`

These call a goal G for elements of lists. G is a goal with some of its arguments left out, such as `atom_length`
in `maplist(atom_length, [ab, c], L)`, and each call adds the elements as its last arguments.

<!-- predicates: apply -->
| Predicate | What it does |
| --- | --- |
| `maplist/2` | `maplist(G, L)`: G succeeds for each element of L. |
| `maplist/3` | `maplist(G, L1, L2)`: G succeeds for each pair of elements of two lists of the same length. |
| `maplist/4` | The same with three lists. |
| `maplist/5` | The same with four lists. |
| `foldl/4` | `foldl(G, L, V0, V)`: calls G with each element, the value so far and the next value, from V0 to V. |
| `foldl/5` | The same with two lists. |
| `foldl/6` | The same with three lists. |
| `include/3` | `include(G, L, In)`: In is the list of the elements of L for which G succeeds. |
| `exclude/3` | `exclude(G, L, Out)`: Out is the list of the elements of L for which G fails. |

### `library(assoc)`

<!-- predicates: assoc -->
| Predicate | What it does |
| --- | --- |
| `empty_assoc/1` | `empty_assoc(Assoc)`: Assoc is an empty association (an AVL tree). |
| `list_to_assoc/2` | `list_to_assoc(Pairs, Assoc)`: Assoc holds the Key-Value pairs of the list. Raises `domain_error(unique_key_pairs, Pairs)` when two pairs share a key. |
| `ord_list_to_assoc/2` | `ord_list_to_assoc(Pairs, Assoc)`: as `list_to_assoc/2` for pairs whose keys rise strictly in the standard order. Raises `domain_error(key_ordered_pairs, Pairs)` otherwise. |
| `get_assoc/3` | `get_assoc(Key, Assoc, Value)`: Value is the value stored under Key. Fails if there is none. |
| `get_assoc/5` | `get_assoc(Key, Assoc0, Old, Assoc, New)`: Old is the value under Key in Assoc0, and Assoc is Assoc0 with New stored there. Fails if Key is absent. |
| `max_assoc/3` | `max_assoc(Assoc, Key, Value)`: Key-Value is the pair with the largest key. Fails on an empty Assoc. |
| `min_assoc/3` | `min_assoc(Assoc, Key, Value)`: Key-Value is the pair with the smallest key. Fails on an empty Assoc. |
| `gen_assoc/3` | `gen_assoc(Key, Assoc, Value)`: each Key-Value pair in turn, in ascending order of key. A ground Key is looked up instead, with no choice point. |
| `put_assoc/4` | `put_assoc(Key, Assoc0, Value, Assoc)`: Assoc is Assoc0 with Value stored under Key, replacing the old value. |
| `del_assoc/4` | `del_assoc(Key, Assoc0, Value, Assoc)`: Value is the value under Key, and Assoc is Assoc0 without that pair. Fails if Key is absent. |
| `del_min_assoc/4` | `del_min_assoc(Assoc0, Key, Value, Assoc)`: Key-Value is the pair with the smallest key, and Assoc is Assoc0 without it. Fails on an empty Assoc0 (the SWI-Prolog manual notes that there it succeeds without binding anything). |
| `del_max_assoc/4` | `del_max_assoc(Assoc0, Key, Value, Assoc)`: the same for the largest key. Fails on an empty Assoc0 (the SWI-Prolog manual notes that there it succeeds without binding anything). |
| `assoc_to_list/2` | `assoc_to_list(Assoc, Pairs)`: Pairs is the list of the Key-Value pairs, in ascending order of key. |
| `assoc_to_keys/2` | `assoc_to_keys(Assoc, Keys)`: Keys is the list of the keys, in ascending order. |
| `assoc_to_values/2` | `assoc_to_values(Assoc, Values)`: Values is the list of the values, in the order of their keys. |
| `is_assoc/1` | `is_assoc(Assoc)`: Assoc is a valid AVL tree: keys rise strictly, each balance mark matches the heights, and the heights of the two sides differ by at most 1. |
| `map_assoc/2` | `map_assoc(G, Assoc)`: the goal G succeeds for every value, called as `call(G, Value)` in key order. |
| `map_assoc/3` | `map_assoc(G, Assoc0, Assoc)`: Assoc has the same keys as Assoc0, and each value is the Y for which `call(G, X, Y)` holds, X being the value in Assoc0. |

### `library(between)`

<!-- predicates: between -->
| Predicate | What it does |
| --- | --- |
| `between/3` | `between(Low, High, X)`: X is each integer from Low to High in turn. |
| `succ/2` | `succ(X, Y)`: Y is X + 1, with X 0 or more. |
| `plus/3` | `plus(X, Y, Z)`: Z is X + Y. Any one of the three may be unbound. |

### `library(format)`

The format text holds directives that start with `~`. `~w` writes an argument as `write/1`, `~p` as `print/1` (which
calls your `portray/1`), `~q` as `writeq/1` and `~k` as `write_canonical/1`; `~W` takes two arguments, a term and a
list of write options, and writes the term as `write_term/2` does. `~a` writes an atom, `~d` an integer, `~f` and `~e`
a float, `~s` a list of codes and `~c` a character code, and `~i` skips an argument. `~E` writes a float as `~e` does,
with a capital `E` before the exponent. `~g` writes a float as the C format `%g` does: the number before the `g` (6
without it) is the count of significant digits, the size of the exponent chooses between the forms of `~f` and `~e`,
and zeros at the end of the fraction are left out; `~G` does the same with a capital `E`. `~D` writes an integer as
`~d` does, with a `,` between each group of three digits of its integer part. `~r` with a number before the `r` (as in
`~16r`) writes an integer in that radix, from 2 to 36 (8 without the number), with small letters for the digits above
9, and `~R` with a number before the `R` (as in `~16R`) does the same with capital letters. `~n` writes a new line, and
`~N` writes one only when the output is not already at the start of a line. `~t` and `~|` set columns, and `~+` with
a number before the `+` (as in `~10+`) sets a column that many columns after the previous column stop, which is the
column the last `~|` or `~+` set or the start of the line, whichever is later (8 without the number). Columns count a
wide East Asian character, such as a kanji, as 2. `~~` writes `~`.

For example, with a file `fmt.pl` that holds this one line, loaded as in chapter 12:

<!-- file: format-file fmt.pl -->
```prolog
:- use_module(library(format)).
```

<!-- check: format-group -->
```text
?- consult('fmt.pl').
true.
?- format("~D~n", [1234567]).
1,234,567
true.
?- format("~g ~2G~n", [0.00000123, 392.65]).
1.23e-06 3.9E+02
true.
?- format("~a~t~6+~a~t~6+|~n", [ab, '日本']).
ab    日本  |
true.
```

<!-- predicates: format -->
| Predicate | What it does |
| --- | --- |
| `format/1` | `format(F)`: writes the format text F. |
| `format/2` | `format(F, Args)`: writes F, with the elements of the list Args in place of its directives. |
| `format/3` | `format(S, F, Args)`: the same on the stream S. |

### `library(html_canvas)`

Generates a self-contained HTML viewer using `<canvas>` or an embedded `<svg>` document, with no external dependencies.
The viewer supports pan, zoom, coordinate readout, grid toggle, light/dark themes, animation playback controls, and PNG or SVG download.
Scenes are `canvas(W, H, Commands)`, `canvas(W, H, Options, Commands)`, `animation(W, H, Frames)`, `animation(W, H, Options, Frames)`, `svg_view(SvgDoc)`, or `svg_view(Options, SvgDoc)`.
Frames are `frame(Commands)`, `frame(Label, Commands)`, or `frame(Label, DurationMs, Commands)`.
Options include `title/1`, `background/1`, `fps/1`, `loop/1`, `grid/1`, `controls/1`, and `theme/1` (`light` or `dark`).
Commands include `clear`, `clear/1`, `rect/5`, `circle/4`, `ellipse/5`, `line/5`, `polyline/2`, `polygon/2`, `arc/6`, `bezier/9`, `quad/7`, `path/2`, `text/4`, and `group/2`.
The entire scene is validated before any output is written. Numbers must fit in the finite IEEE-754 double range supported by JavaScript. Cyclic terms raise `resource_error(cyclic_term)`, unbound terms raise `instantiation_error`, and invalid scenes raise `type_error(html_canvas_scene, Scene)`.
Embedded JSON escapes `<`, `>`, `&`, U+2028, and U+2029 so values cannot break out of the `<script>` tag.

<!-- predicates: html_canvas -->
| Predicate | What it does |
| --- | --- |
| `html_canvas_atom/2` | `html_canvas_atom(Scene, Atom)` serializes Scene as a complete HTML viewer document into Atom. |
| `html_canvas_codes/2` | `html_canvas_codes(Scene, Codes)` does the same into a list of Unicode character codes. |
| `html_canvas_write/2` | `html_canvas_write(S, Scene)` writes the HTML viewer directly to text stream S without a trailing newline. |
| `html_canvas_file/2` | `html_canvas_file(Path, Scene)` validates Scene first, then writes the HTML viewer as UTF-8 to Path. |

### `library(json)`

`json_atom(V, '{"tags":["mosa",null]}')` gives `V = object([tags-[string(mosa),null]])`.
Objects hold a list of `Key-Value` pairs with atom keys, preserving order and duplicates. Arrays are lists.
Strings are `string(Atom)`, so `string(true)` differs from `true`. Numbers, `true`, `false` and `null` stand for themselves.
To write, give a ground, acyclic value with finite numbers. For example, `json_atom([1,true], A)` gives `A = '[1,true]'`.
Malformed JSON, including unpaired surrogates, raises `syntax_error(json)`. Float overflow raises `syntax_error(float_overflow)`.
Errors give the token's line and column. On streams without positions, counting starts at each call to `json_read/2`.

<!-- predicates: json -->
| Predicate | What it does |
| --- | --- |
| `json_atom/2` | `json_atom(Value, Atom)` reads one complete JSON document from Atom. If Atom is a variable, it returns compact JSON. |
| `json_codes/2` | `json_codes(Value, Codes)` does the same with a list of Unicode character codes. |
| `json_read/2` | `json_read(S, Value)` reads one JSON value at a time from text stream S. Numbers, `true`, `false` and `null` need whitespace before another of them; objects, arrays and strings do not. At the end it returns `end_of_file`. |
| `json_write/2` | `json_write(S, Value)` writes compact JSON to text stream S without a trailing newline. |

### `library(ordsets)`

<!-- predicates: ordsets -->
| Predicate | What it does |
| --- | --- |
| `is_ordset/1` | `is_ordset(Set)`: Set is a proper list whose elements rise strictly in the standard order. |
| `ord_empty/1` | `ord_empty(Set)`: Set is the empty ordered set `[]`. |
| `ord_seteq/2` | `ord_seteq(Set1, Set2)`: the two sets are equal (`==`). |
| `list_to_ord_set/2` | `list_to_ord_set(List, Set)`: Set is List sorted, with duplicates removed. |
| `ord_intersect/2` | `ord_intersect(Set1, Set2)`: the two sets share at least one element. |
| `ord_disjoint/2` | `ord_disjoint(Set1, Set2)`: the two sets share no element. |
| `ord_intersection/2` | `ord_intersection(Sets, Intersection)`: Intersection holds the elements in every set of the list Sets. Fails when Sets is `[]`. |
| `ord_intersection/3` | `ord_intersection(Set1, Set2, Intersection)`: Intersection holds the elements of both sets. |
| `ord_intersection/4` | `ord_intersection(Set1, Set2, Intersection, Difference)`: as `ord_intersection/3`, and Difference is `ord_subtract(Set2, Set1, Difference)`. |
| `ord_add_element/3` | `ord_add_element(Set, Element, NewSet)`: NewSet is Set with Element added. |
| `ord_del_element/3` | `ord_del_element(Set, Element, NewSet)`: NewSet is Set without Element. |
| `ord_selectchk/3` | `ord_selectchk(Element, Set, Rest)`: Rest is Set without Element. Fails if Element is not in Set. Either set may be the unbound one: when Set is unbound, Set is Rest with Element added, and the call fails if Element is already in Rest. |
| `ord_memberchk/2` | `ord_memberchk(Element, Set)`: Element is in Set (a test by `compare/3`, with no choice point). |
| `ord_range/4` | `ord_range(Set, Low, High, Range)`: Range holds the elements of Set from Low to High, both ends included. |
| `ord_subset/2` | `ord_subset(Sub, Super)`: every element of Sub is in Super. |
| `ord_subtract/3` | `ord_subtract(Set, Remove, Rest)`: Rest holds the elements of Set that are not in Remove. |
| `ord_union/2` | `ord_union(Sets, Union)`: Union holds the elements that are in at least one set of the list Sets. |
| `ord_union/3` | `ord_union(Set1, Set2, Union)`: Union holds the elements of either set. |
| `ord_union/4` | `ord_union(Set1, Set2, Union, New)`: as `ord_union/3`, and New is `ord_subtract(Set2, Set1, New)`. |
| `ord_symdiff/3` | `ord_symdiff(Set1, Set2, Difference)`: Difference holds the elements that are in exactly one of the two sets. For example `ord_symdiff([1, 2], [2, 3], X)` gives `X = [1, 3]`. |

### `library(pairs)`

<!-- predicates: pairs -->
| Predicate | What it does |
| --- | --- |
| `pairs_keys_values/3` | `pairs_keys_values(Pairs, Keys, Values)`: Pairs is the list of `Key-Value` terms whose keys are Keys and whose values are Values. Works in either direction. |
| `pairs_keys/2` | `pairs_keys(Pairs, Keys)`: Keys is the list of the keys of Pairs. |
| `pairs_values/2` | `pairs_values(Pairs, Values)`: Values is the list of the values of Pairs. |
| `group_pairs_by_key/2` | `group_pairs_by_key(Pairs, Groups)`: joins neighbouring pairs whose keys are `==` into one `Key-Values` term. To gather every key, sort Pairs first with `keysort/2`, which keeps pairs that are the same, unlike `sort/2`. |
| `transpose_pairs/2` | `transpose_pairs(Pairs, Transposed)`: swaps key and value in each pair and orders the result by the new keys with `keysort/2`. |
| `map_list_to_pairs/3` | `map_list_to_pairs(F, List, Pairs)`: Pairs holds `Key-X` for each X of List, where `call(F, X, Key)` gives the key. |

### `library(strings)`

<!-- predicates: strings -->
| Predicate | What it does |
| --- | --- |
| `atomic_list_concat/2` | Joins the atoms and numbers of a list into one atom. |
| `atomic_list_concat/3` | `atomic_list_concat(L, Sep, A)`: joins them with Sep between them. With L unbound, splits A at each Sep. |
| `split_atom/4` | `split_atom(Text, Seps, Pad, Parts)`: splits Text at each character of Seps, and removes the characters of Pad around each part. |
| `upcase_atom/2` | The atom with its letters made capital. |

### `library(svg)`

Serializes declarative Prolog terms to SVG 1.1 XML, escaping `&`, `<`, `>`, `"`, and `'` automatically.
Documents are `svg(Width, Height, Elements)` or `svg(Width, Height, Attrs, Elements)` with positive finite dimensions; `xmlns` and `viewBox` are added when omitted.
Elements include `rect/5`, `circle/4`, `ellipse/5`, `line/5`, `polyline/2`, `polygon/2`, `path/2`, `text/4`, `group/2`, `defs/1`, `use/4`, `title/1`, `linear_gradient/6`, `radial_gradient/5`, and generic `element/3` (with `text_node/1` children).
Attributes are arity-1 compound terms `Name(Value)` with unique ASCII XML QNames that do not duplicate an element's fixed attributes (generic `element/3` tag names also require an ASCII XML QName); `transform` also accepts a list of `translate`, `rotate`, `scale`, `skew_x`, `skew_y`, and `matrix` terms.
The entire document is validated before writing. Cyclic terms raise `resource_error(cyclic_term)`, unbound terms raise `instantiation_error`, and invalid documents (including disallowed XML control characters) raise `type_error(svg_document, Doc)`.

<!-- predicates: svg -->
| Predicate | What it does |
| --- | --- |
| `svg_atom/2` | `svg_atom(Doc, Atom)` serializes the SVG document Doc into Atom. |
| `svg_codes/2` | `svg_codes(Doc, Codes)` does the same into a list of Unicode character codes. |
| `svg_write/2` | `svg_write(S, Doc)` writes Doc directly to text stream S without a trailing newline. |
| `svg_file/2` | `svg_file(Path, Doc)` validates Doc first, then writes it as UTF-8 to Path. |

### `library(dcg)`

<!-- predicates: dcg -->
| Predicate | What it does |
| --- | --- |
| `expand_term/2` | `expand_term(T, E)`: translates the grammar rule `H --> B` into a clause E. A term that is not a rule comes back unchanged. An unbound T is an instantiation error. |

### `library(japanese)`

<!-- predicates: japanese -->
| Predicate | What it does |
| --- | --- |
| `ひらがな_カタカナ/2` | Hiragana to katakana, or back when only the second argument is given. |
| `全角_半角/2` | Full-width letters, digits and symbols to half-width, or back when only the second argument is given. |
| `読み幅/2` | The width of a text on screen: 2 for each wide character, such as a kanji, and 1 for the others. |

## Differences from ISO

Mosa follows ISO/IEC 13211-1 and its corrigenda. Where it does not, or where ISO leaves the choice to each system:

- Integers have no size limit, and the flag `bounded` is `false`. Only the memory limit (`--heap-max`) stops a
  result. `^` and `<<`, and the two-argument `+`, `-`, `*` and the bit operations (`/\`, `\/`, `xor` and `\`) with a
  big integer argument, estimate the size of the result first, and stop the query before computing it when the
  estimate is more than the memory left. The other operations, such as `//`, `mod`, `gcd/2`, `abs/1` and `-` of one
  argument, compute the result first and stop the query when it is stored. `max_integer` and `min_integer` stay the
  largest and the smallest 64-bit integers. An integer beyond the range of a float raises
  `evaluation_error(float_overflow)` wherever evaluation must turn it into a float: with a float in `+`, `-`, `*`, `/`
  and `^`, in `**` and the float functions such as `sqrt/1`, `log/1` and `sin/1`, in an arithmetic comparison with a
  float (`<`, `=:=` and the others), in `min/2` and `max/2` with a float, and in `float/1`. `/` of two integers raises
  it only when the quotient is beyond that range: `2^2000 / 3` raises it, and `2^2000 / 2^1999` is `2.0`. The
  standard order (`compare/3`, `@<`) compares such an integer with a float without an error. Floats are 64-bit, and
  Mosa writes the shortest text that reads back as the same float.
- `unknown` takes only `error` and `fail`, and the three `float_*` flags take only `error`.
- Modules (chapter 12) use the syntax of part 2 of the standard (ISO/IEC 13211-2), and a module holds predicates and
  operators. Atoms are the same in every module.
- The predicates marked with a dash above are additions to ISO. `format/2`, `between/3`, `member/2`, `append/3` and
  the other predicates of the libraries are not built in, and need `use_module`.
- Full-width punctuation is read as half-width only when the flag `japanese_punctuation` is `true` (chapter 11).
- A file opened for reading is read as it is needed, not all at once when it is opened, and text another program
  appends later can be read when more input is needed, including after a peek has seen the end of the file. What
  all open streams have read counts against the memory limit (`--heap-max`) together with the heap, counted each
  time more is read, and reading past it stops the query at that limit. Loading a Prolog text (`consult` and the
  others) takes a regular file only, not a device or a pipe, under the same limit, and opening a file to append
  to it follows the same rule for the text that is already there.

The reasons for these choices, clause by clause, are in the
[ISO interpretation notes](https://github.com/SilentMalachite/mosa-prolog/blob/main/docs/iso-notes.md) of the
source tree.

## Known limits

The [CHANGELOG](../../../CHANGELOG.md) lists the known limits of the current version, and is updated when one is found
or removed. Among them:

- Typing Japanese in the console window of Windows has not been verified.
- `mosac build --debug` links the runtime library built with optimization, and the libraries are not traced.
- The debugger (chapter 15) numbers variables per line, so `_G1` in two port lines, including the lines that `g` writes,
  may be different variables.
- While Mosa leaps, it opens a box only for a call of a predicate with a spy point, so the depth and the list of `g`
  leave out the calls made during the leap. Boxes opened earlier, in creep, are still counted. In a directive, or an
  `initialization/1` goal, while a file loads, they count only the boxes opened in that directive.
- A `mosa` whose input is not a terminal reads no commands: it writes the port lines and goes on.
- A file of yours cannot define a predicate with the name and arity of one of the nine debugger predicates, such as
  `trace/0` or `spy/1`.
- While Mosa traces, a tail call keeps its box, so a deep recursion uses more memory.
- `r` (retry) does not undo side effects, such as output.
- A program that `mosac build` makes shows no ports. `trace` and the others only change the state, and
  `mosac build --debug` (a trace of clauses, chapter 13) is a different thing. `mosatest` and an embedded `Machine` have no console either, so the debugger predicates only change state there.
- A grammar rule that `phrase/2,3` calls shows the unifications of the translated body, as in `[a,a]=[a|_G1]`.
- `a` typed at a port inside a cleanup of `setup_call_cleanup/3` that is running stops that cleanup and the cleanups that the same cut runs after it.
- A goal that you write as `system:Goal`, a predicate whose name starts with `$`, the goals that built-ins run for themselves, and the calls that a library predicate makes inside itself are not traced. Your own goals that a library predicate calls, as `maplist/2` does, are traced, and so is a single goal that you write with a library's name, as `lists:append(X, Y, Z)`; the goals of a control construct after `lists:` and a `lists:` goal that a library predicate calls for you are not.
- A port that stops reads, as its command, what `get_char/1` and the like left of the line, as the `;` prompt does:
  `na` typed for `trace, get_char(C)` aborts at the Exit port. Only the end of the line that `read/1` leaves is dropped.
- Pressing Enter at a port that Mosa reached in leap mode switches the debugger to creep, and the prompt becomes
  `[trace]`.
- `a` (abort) in an `initialization/1` goal makes the load fail but keeps the clauses it read, as an error in such a
  goal does. The same holds in a file that a directive loaded, in either form. In a `:- Goal` directive, the load is undone, and so are the on/off switch, the mode and the leashed ports of the debugger that the directive changed, as in `:- trace, foo.`; spy points stay.
- When a `:- Goal` directive fails or raises an error, the load is undone, and so is an `n` (nodebug) typed inside
  it: the on/off switch, the mode and the leashed ports of the debugger return to what they were before the load. When an
  `initialization/1` goal fails, the load keeps its clauses and the `n` stays.
- The depth limit 10 of the port lines is that of `write_term/2,3` `max_depth/1`, so a list nested in the first
  element is not cut, however deeply: element i of a list counts as depth d+i-1.
- On Windows, Mosa does not start while Smart App Control is on (chapter 2).
- In an arithmetic step with big integers, Mosa checks that the result fits in the memory left, and that check
  counts the memory of terms no longer used as taken. So such a step can stop at the memory limit although a garbage
  collection would have made room.
- Arithmetic works on copies of the big integers it reads, so the largest integer it can use is below the memory
  limit: reading one, as in `A > 0` or `A mod 7`, stops once the integer takes about half of the limit, and an
  operation with a result as large, as in `A + 0`, at about a third.
- An integer in a text that Mosa reads is turned into a number in full before it is compared with the memory limit.
  So reading a very long integer takes several times the memory of its text before it stops at the limit.

---

[Index](README.md) · Previous: [13. Building executables with `mosac`](13-mosac.md) · Next: [15. The debugger](15-debugger.md)

# Lang Parser / CFG / VM Compiler

Проект компилятора языка **Lang** на языке C. Проект выполняет лексический и синтаксический анализ исходных файлов, строит абстрактное синтаксическое дерево (AST), формирует графы потока управления (CFG) для методов и генерирует ассемблерный листинг для целевой виртуальной машины **Lang** (PDSL / RemoteTasks).

В репозитории также находятся отдельные демонстрационные утилиты для вывода AST и CFG, а также пять исходных примеров.

## Содержание

- [Возможности](#возможности)
- [Структура проекта](#структура-проекта)
- [Требования](#требования)
- [Сборка](#сборка)
- [Исполняемые программы](#исполняемые-программы)
- [Язык Lang](#язык-lang)
- [Встроенный ассемблер](#встроенный-ассемблер)
- [Целевая виртуальная машина](#целевая-виртуальная-машина)
- [Сборка и запуск через RemoteTasks](#сборка-и-запуск-через-remotetasks)
- [Ограничения текущей реализации](#ограничения-текущей-реализации)

## Возможности

- Лексический анализатор на **Flex** и синтаксический анализатор на **Bison**.
- Представление исходного текста в виде AST.
- Построение CFG для каждого метода: последовательности операций, ветвления, циклы `while` и `repeat`, переходы `break`.
- Формирование DOT-файлов для отдельных графов методов и общего графа вызовов.
- Генерация ассемблерного листинга целевой VM Lang.
- Динамическое представление значений с отдельным тегом типа.
- Кадры функций, вызовы методов, рекурсия, локальные переменные и временные слоты.
- Массивы, строковые литералы, ввод и вывод через инструкции целевой архитектуры.
- Обобщённая вставка целевых инструкций через `asm("mnemonic", ...)`.

## Структура проекта

```text
lang_parser_cfg_operations/
├── CMakeLists.txt
├── grammar/
│   ├── lexer.l             # Flex: лексический анализатор
│   └── parser.y            # Bison: грамматика и построение AST
├── include/
│   ├── ast.h               # Узлы AST и операции над ними
│   ├── errors.h            # Коллекция ошибок парсера
│   ├── parser_api.h        # Публичный интерфейс парсера
│   ├── cfg.h               # Структуры CFG и публичный интерфейс
│   └── codegen.h           # Структуры VM и интерфейс генератора
├── src/
│   ├── ast.c
│   ├── errors.c
│   ├── parser_api.c
│   ├── main.c              # parser_demo
│   ├── cfg.c
│   ├── cfg_main.c          # cfg_demo
│   ├── codegen.c
│   └── compiler_main.c     # compiler_demo
├── vm/
│   └── lang.target.pdsl    # Целевая архитектура Lang
├── examples/
│   ├── 01_arithmetic_functions.lang
│   ├── 02_dynamic_types.lang
│   ├── 03_arrays.lang
│   ├── 04_io_calculator.lang
│   └── 05_recursive.lang
```

## Требования

Для сборки необходимы:

- C-компилятор с поддержкой **C11** (например, GCC или Clang);
- **CMake 3.20** или новее;
- **Bison 3.8** или новее;
- **Flex 2.6** или новее;
- стандартная библиотека C и системная математическая библиотека `libm`.

Для Ubuntu/Debian зависимости можно установить командой:

```bash
sudo apt update
sudo apt install build-essential cmake bison flex
```

Для визуализации DOT-файлов дополнительно потребуется Graphviz:

```bash
sudo apt install graphviz
```

## Сборка

Выполните команды из корня репозитория:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

После успешной сборки в каталоге `build/` будут доступны три исполняемых файла:

- `build/parser_demo`;
- `build/cfg_demo`;
- `build/compiler_demo`.

CMake генерирует исходники парсера и лексера в `build/generated/` из файлов `grammar/parser.y` и `grammar/lexer.l`.

## Исполняемые программы

### `parser_demo` — вывод AST

Принимает путь к исходному файлу и путь выходного текстового файла:

```bash
./build/parser_demo examples/01_arithmetic_functions.lang build/01_arithmetic_functions.ast.txt
```

Утилита разбирает входной текст и записывает дерево разбора. При синтаксических ошибках сообщения выводятся в stderr, а программа завершается с ненулевым кодом.

### `cfg_demo` — построение CFG и графа вызовов

Общий формат:

```bash
./build/cfg_demo [-o output_dir] input1.lang [input2.lang ...]
```

Например:

```bash
./build/cfg_demo -o build/cfg examples/01_arithmetic_functions.lang examples/03_arrays.lang
```

В `build/cfg/` будут записаны DOT-файлы для методов и `call_graph.dot`. Если `-o` не указан, граф каждого метода сохраняется рядом с его исходным файлом, а общий граф вызовов — рядом с файлом, содержащим `main` (либо рядом с первым обнаруженным методом, если `main` отсутствует).

Для преобразования DOT в PNG:

```bash
dot -Tpng build/cfg/call_graph.dot -o build/cfg/call_graph.png
```

### `compiler_demo` — генерация ASM

Общий формат:

```bash
./build/compiler_demo --asm output.asm [--cfg-dir directory] input.lang [input.lang ...]
```

Пример компиляции арифметической программы:

```bash
mkdir -p build/remote/listings
./build/compiler_demo --asm build/remote/listings/01_arithmetic_functions.asm examples/01_arithmetic_functions.lang
```

Пример с дополнительной записью CFG:

```bash
./build/compiler_demo --asm build/remote/listings/01_arithmetic_functions.asm --cfg-dir build/cfg examples/01_arithmetic_functions.lang
```

`compiler_demo` объединяет переданные исходные файлы в один набор методов. Имена определений должны быть уникальными. По умолчанию требуется метод `main` без параметров; генератор помещает стартовый фрагмент в начало секции Code и формирует последовательность `init`, `call main`, `hlt`.

## Язык Lang

Методы объявляются ключевым словом `method`. Типы параметров, локальных переменных и возвращаемого значения могут указываться явно. Локальные переменные размещаются в секции `var`.

Пример метода с типизированными параметрами и возвращаемым значением:

```text
method add(a: int, b: int): int
begin
    a + b;
end;

method main(): int
var result;
begin
    result := add(20, 22);
    print(result);
    print("\n");
    result;
end;
```

Поддерживаются следующие группы конструкций:

- объявления методов и их сигнатур;
- локальные переменные и типы `bool`, `byte`, `int`, `uint`, `long`, `ulong`, `char`, `string`;
- массивы с указанием элемента через `array[...] of ...`;
- литералы `true`, `false`, строковые, символьные, десятичные, шестнадцатеричные (`0x...`) и двоичные (`0b...`);
- присваивание `:=`;
- арифметические операции `+`, `-`, `*`, `/`, `%`;
- сравнения `==`, `!=`, `<`, `<=`, `>`, `>=`;
- логические операции `&&`, `||`, унарное `!`;
- побитовые операции `&`, `|`, `^`, `~`, сдвиги `<<`, `>>`;
- вызовы методов и индексирование массивов;
- условные операторы `if ... then ... else`;
- циклы `while ... do` и `repeat ... while/until`;
- `break` для выхода из текущего цикла.

В текущей грамматике нет отдельного оператора `return`. Возвращаемое значение метода задаётся последним выражением, которое ведёт к выходу из тела метода. В методе без возвращаемого типа можно завершать тело без результирующего выражения.

Встроенные операции не реализованы в компиляторе как отдельные имена функций. Например, `print`, `input`, `toint`, `charcode`, `newarray` и `length` могут быть объявлены обычными методами непосредственно в соответствующем исходном файле и вызывать целевые инструкции через `asm`.

## Встроенный ассемблер

Конструкция `asm` предназначена для включения инструкции целевой VM непосредственно в исходный текст:

```text
method print(value)
begin
    asm("printv", value);
end;
```

Первый аргумент `asm` должен быть строковым литералом с мнемоникой. Остальные аргументы задают операнды инструкции:

- идентификатор переменной преобразуется в адрес её слота относительно FP;
- выражение сначала вычисляется и помещается во временный слот, после чего его адрес передаётся инструкции.

Мнемоника должна состоять из букв, цифр и символа подчёркивания и начинаться с буквы или подчёркивания. Компилятор не хранит перечень всех инструкций VM: допустимость конкретной мнемоники и операндов проверяется RemoteTasks-ассемблером по файлу `vm/lang.target.pdsl`.

Пример обёрток ввода и преобразования строки из `examples/04_io_calculator.lang`:

```text
method input(): string
var value: string;
begin
    asm("inputv");
    asm("inputstr", value);
    value;
end;

method charcode(text: string): int
var result: int;
begin
    asm("charcode", result, text);
    result;
end;
```

## Целевая виртуальная машина

Целевая архитектура описана в `vm/lang.target.pdsl` и называется `Lang`. Она использует два банка памяти:

- `Code` — диапазон адресов `0x0000..0xffff`;
- `Data` — диапазон адресов `0x0000..0xffff`.

Оба банка имеют 8-битную ячейку и big-endian представление. Основные регистры:

| Регистры | Разрядность | Назначение |
|---|---:|---|
| `PC`, `SP`, `FP`, `HP`, `ILEN`, `INPUT_PTR`, `INPUT_LENGTH` | 32 бита | Счётчик команд, стек, кадр функции, граница кучи, состояние ввода |
| `RV`, `RTAG` | 64 бита | Полезная нагрузка и тег возвращаемого значения |
| `INPUT_REG`, `OUTPUT_REG` | 8 бит | Побайтовый ввод и вывод |

Каждое динамическое значение занимает 16 байт в банке Data: 8 байт полезной нагрузки и 8 байт тега. Локальные переменные и временные значения размещаются в кадре функции относительно FP. Параметры располагаются по отрицательным смещениям относительно FP. Стек растёт в сторону увеличения адресов, куча выделяется в направлении уменьшения адресов; обе области используют банк Data.

Архитектура содержит инструкции загрузки и перемещения значений, арифметики и сравнений, логических и побитовых операций, условных и безусловных переходов, вызова и возврата из функции, ввода/вывода, индексирования и выделения массивов, проверки тегов и завершения программы. Публичные мнемоники, например `movv`, `dadd64`, `call`, `printv`, `inputv`, `inputstr`, `allocarray`, `arraylen`, `charcode` и `toint`, определены в PDSL-файле.

## Сборка и запуск через RemoteTasks

RemoteTasks — внешний инструмент; его исполняемый файл и доступ к серверу в исходный архив проекта не входят. Приведённые ниже команды предполагают, что менеджер установлен по пути `remotetasks/Portable.RemoteTasks.Manager.exe`, а текущий каталог терминала — корень репозитория.

### 1. Проверить архитектуру

```bash
remotetasks/Portable.RemoteTasks.Manager.exe -s ValidateArchDefSyntax definitionFile vm/lang.target.pdsl archName Lang
```

Команда возвращает ID задачи. Дождаться её завершения:

```bash
remotetasks/Portable.RemoteTasks.Manager.exe -g ID_ПРОВЕРКИ -w
```

Проверить и разрешить модель архитектуры:

```bash
remotetasks/Portable.RemoteTasks.Manager.exe -s ResolveArchModel definitionFile vm/lang.target.pdsl archName Lang
remotetasks/Portable.RemoteTasks.Manager.exe -g ID_МОДЕЛИ -w
```

Повторять проверку архитектуры требуется после изменения `vm/lang.target.pdsl`.

### 2. Сгенерировать ASM

Для калькулятора:

```bash
mkdir -p build/remote/listings
./build/compiler_demo --asm build/remote/listings/04_io_calculator.asm examples/04_io_calculator.lang
```

### 3. Собрать ASM через RemoteTasks

```bash
remotetasks/Portable.RemoteTasks.Manager.exe -s AssembleDebug sourcesDir build/remote/listings definitionFile vm/lang.target.pdsl archName Lang asmListing build/remote/listings/04_io_calculator.asm
```

Скопировать ID сборки и дождаться завершения:

```bash
remotetasks/Portable.RemoteTasks.Manager.exe -g ID_СБОРКИ -w
```

При успешной сборке получить бинарный результат в общий каталог:

```bash
remotetasks/Portable.RemoteTasks.Manager.exe -g ID_СБОРКИ -r out.ptptb -q -o build/remote/listings/04_io_calculator.ptptb
```

### 4. Запустить интерактивную программу

Для программ, ожидающих ввод с клавиатуры, используется интерактивный байтовый режим `-ib`:

```bash
remotetasks/Portable.RemoteTasks.Manager.exe -ib -q -w -s ExecuteBinaryWithInteractiveInput definitionFile vm/lang.target.pdsl archName Lang binaryFileToRun build/remote/listings/04_io_calculator.ptptb codeRamBankName Code ipRegStorageName PC finishMnemonicName hlt stdinRegStName INPUT_REG stdoutRegStName OUTPUT_REG
```

Ввод и вывод программы будут подключены к текущему терминалу. Для калькулятора можно вводить операции `+`, `-`, `*`, `/`, затем операнды и `q` для завершения.

Все локальные результаты примера располагаются в `build/remote/listings/`:

```text
build/remote/listings/
├── 04_io_calculator.asm
└── 04_io_calculator.ptptb
```

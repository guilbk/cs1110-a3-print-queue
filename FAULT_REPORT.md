# Assignment III · Звіт про розслідування

## Середовище

- Windows 11, Visual Studio Community 2022 (17.14).
- Компілятор MSVC `cl` 19.44.35230 для x64. Для UBSan окремо Clang 19.1.5, який ставиться компонентом Visual Studio «C++ Clang Compiler for Windows».
- Налагоджувач Visual Studio 2022.
- Збірка і запуск у Developer PowerShell for VS 2022:

```powershell
cl /nologo /std:c++17 /EHsc /Zi /Od /W4 main.cpp job.cpp planner.cpp report.cpp diagnostics.cpp /Fe:print_queue.exe
cl /nologo /std:c++17 /EHsc /Zi /Od /W4 tests.cpp job.cpp planner.cpp report.cpp diagnostics.cpp /Fe:tests.exe
.\tests.exe
.\print_queue.exe demo
.\print_queue.exe busy --debug
.\print_queue.exe bulk
```

Спочатку тести дописано за контрактом із README і запущено на початковому коді: 15 перевірок упали. Далі дефекти виправлялись по одному, кожен окремим комітом, і після кожного тести та всі три сценарії запускались знову. Кількість невдалих перевірок ішла 15, 11, 8, 4, 0.

## Дефекти

| № | Сценарій або назва тесту | Очікувано | Фактично до | Першопричина і виправлення | Результат після |
| --- | --- | --- | --- | --- | --- |
| 1 | `test_job_limits` («limits: 100 pages, 50 copies is valid»), `test_invalid_jobs_in_arrival_order`; сценарій `busy`, завдання 203 (1 сторінка, 50 копій) | 50 копій входить у межі 1..50, завдання 203 потрапляє в план | `valid_job` повертає false для 50 копій; у `busy` бачимо `Invalid: 203` і `WARN event=invalid_job job_id=203` | `job.cpp`, `valid_job`: верхня межа копій була `job.copies < 50`, тобто 50 відкидалось. Виправлено на `job.copies <= 50` (коміт f338190) | Тести меж проходять. У `busy` тепер `Invalid:` порожній, а 203 стоїть у `Deferred`, бо 50 аркушів не влазять у бюджет |
| 2 | `test_duplex_sheets` («duplex: 2 copies of 5 pages = 6 sheets» і ще дві перевірки); завдання 202 у `busy` (3 сторінки, 2 копії, duplex) | 5 сторінок duplex це 3 аркуші на копію, на 2 копії 6 аркушів. Для 202 має бути 4 аркуші | 5 аркушів замість 6, 3 замість 4 для (3 стор., 2 копії), 2 замість 3 для (1 стор., 3 копії). У DEBUG логу до виправлень для 202 видно `sheets=3` | `job.cpp`, `required_sheets`: округлення вгору робилось один раз для всіх сторінок усіх копій `(pages * copies + 1) / 2`. Кожна копія друкується окремо, тому округлювати треба на копію. Тепер `(pages + 1) / 2` на копію і потім множення на `copies` (коміт 2728948) | 6, 4 і 3 аркуші, simplex без змін (10). Після всіх виправлень DEBUG лог `busy` показує для 202 `sheets=4` |
| 3 | `test_urgent_first_then_arrival_order`, `test_urgent_gets_last_sheets`; сценарій `busy` | Спершу urgent, потім normal, у межах пріоритету порядок надходження. У `busy` першим іде 202 і отримує папір | Тест падає. Окремий запуск того самого набору завдань на коді до виправлень дав порядок 51, 53, 52, 54 замість 52, 54, 51, 53. У `busy` 201 і 204 забирають 7 аркушів, а 202 (urgent) іде в `Deferred: 202` | `planner.cpp`, `prioritize`: компаратор `left.priority < right.priority`. У `enum class Priority { normal, urgent }` normal це 0, urgent це 1, тому normal сортувався першим. Виправлено на `>`. `stable_sort` зберігає порядок надходження всередині пріоритету (коміт cf30fe3) | Тести пріоритету проходять. `busy`: Job 202 (4 аркуші), Job 204 (1), `Deferred: 201 203`, разом 5 аркушів, лишилось 3 |
| 4 | `test_large_cost_fits_64_bits` («cost: 3200 sheets at 1 000 000»), `test_bulk_plan_to_report`; сценарій `bulk` | Job 301: 3200 × 1 000 000 = 3200000000, загальна вартість 3204000000 | `cost_micros=-1094967296`, `Total cost (micro-UAH): -1090967296` | `report.cpp:23`: `job.sheets * price_per_sheet_micros` множить два `int`, тож добуток рахується в 32 бітах і переповнюється ще до запису в `std::int64_t`. Знакове переповнення це UB. Тепер `static_cast<std::int64_t>(job.sheets) * price_per_sheet_micros` (коміт 0aab051) | `cost_micros=3200000000`, загальна 3204000000. UBSan більше нічого не ловить |

Демо-сценарій до й після виправлень дає те, що в README: 101 і 102 заплановані, 103 недійсне, використано 8 аркушів, лишилось 2.

## Спостереження в налагоджувачі

Симптом: у сценарії `busy` термінове завдання 202 опиняється у `Deferred`, а звичайні 201 і 204 друкуються. У звіті (`report.cpp`, `render_report`) це видно як `Deferred: 202`, але сам звіт тільки показує план, який йому передали.

Початковий код із доданим DEBUG записом (див. «Цільовий лог») зібрано з `/Zi /Od`, `print_queue.exe busy` запущено в налагоджувачі Visual Studio. Точка зупинки в `planner.cpp`, функція `make_plan`, на рядку `prioritize(valid);`.

- Перед викликом у Locals `valid` має 3 елементи: 201 (normal), 202 (urgent), 204 (normal). Завдання 203 сюди вже не потрапило, воно лежить у `plan.invalid` (це дефект 1, окремий від цього симптому).
- Після F10 через `prioritize` порядок у `valid` став 201, 204, 202. Це перше рішення, яке розходиться з контрактом: очікувано 202, 201, 204.
- Далі точка зупинки в `consider_job` на `const int sheets = required_sheets(job);`. На третьому зупиненні `job.id = 202`, `plan.remaining_sheets = 1`. Через F11 заходимо в `required_sheets` (`job.cpp`): `total_pages = 6`, функція повертає 3 (очікувано 4, це дефект 2). У Call Stack видно `required_sheets` ← `consider_job` ← `make_plan` ← `main`.
- Повернувшись у `consider_job`, бачимо `sheets = 3 > remaining_sheets = 1`, тому 202 іде в `plan.deferred`.

Висновок: помилку стало видно у звіті, але перше неправильне рішення приймає `prioritize` у `planner.cpp`. Неправильна кількість аркушів для duplex приходить із `job.cpp` і на цей симптом не впливає, бо на момент розгляду 202 лишається лише 1 аркуш.

## Цільовий лог

Запис додано в `planner.cpp`, функція `consider_job`, перед рішенням про бюджет:

```
DEBUG event=job_considered job_id=<id> priority=<normal|urgent> sheets=<аркуші> remaining=<залишок>
```

Гіпотеза: 202 відкладається не тому, що йому не вистачає паперу взагалі, а тому, що планувальник розглядає його останнім, коли звичайні завдання вже забрали бюджет. Запис показує порядок розгляду, пріоритет, порахований `sheets` і залишок саме в момент рішення.

Запис додано вже після виправлень, тому його перевірено на коді до виправлень. Такий стан можна відтворити, повернувши чотири коміти з виправленнями в окремій гілці:

```powershell
git switch -c before-fixes
git revert --no-edit 0aab051 cf30fe3 2728948 f338190
```

Запуск `print_queue.exe busy --debug` у цьому стані:

```
WARN event=invalid_job job_id=203 reason=limits
DEBUG event=job_considered job_id=201 priority=normal sheets=6 remaining=8
INFO event=job_scheduled job_id=201 sheets=6
DEBUG event=job_considered job_id=204 priority=normal sheets=1 remaining=2
INFO event=job_scheduled job_id=204 sheets=1
DEBUG event=job_considered job_id=202 priority=urgent sheets=3 remaining=1
INFO event=job_deferred job_id=202 reason=budget
```

Гіпотеза підтверджується: urgent розглядається останнім при `remaining=1`. Також видно `sheets=3` для 3 сторінок duplex на 2 копії, що збігається з дефектом 2. Після виправлень той самий запуск показує `job_id=202 priority=urgent sheets=4 remaining=8` першим рядком.

Тест `test_debug_record_by_level` у `tests.cpp`:

- «log: debug shows job_considered with ID, priority, sheets and budget» і «log: debug shows the normal job after the urgent one» перевіряють запис у `debug`;
- «log: info has no DEBUG records» і «log: info keeps INFO records» перевіряють `info`;
- «log: off is silent» перевіряє, що `off` нічого не пише;
- «log: info and debug give the same plan and report» і «log: off and debug give the same plan and report» перевіряють, що рівень логування не міняє план і звіт.

Окремо порівняно stdout `print_queue.exe busy`, `busy --info` і `busy --debug`: звіт однаковий, логи йдуть тільки в stderr.

## Перевірка UBSan

Команда з README (режим зупинки, без runtime UBSan):

```powershell
clang++ -std=c++17 -g -gcodeview '-Wl,/DEBUG' -O0 -fsanitize=signed-integer-overflow -fsanitize-trap=signed-integer-overflow main.cpp job.cpp planner.cpp report.cpp diagnostics.cpp -o print_queue_ubsan.exe
.\print_queue_ubsan.exe bulk
```

До виправлення програма нічого не друкує і завершується з кодом `0xC000001D` (Illegal Instruction). У налагоджувачі (`print_queue_ubsan.exe` з аргументом `bulk`) зупинка на винятку `0xC000001D: Illegal Instruction`, перший кадр із кодом проєкту `summarize` у `report.cpp`, рядок 23: `const std::int64_t cost = job.sheets * price_per_sheet_micros;`. У Locals `job.id = 301`, `job.sheets = 3200`, `price_per_sheet_micros = 1000000`. Добуток 3 200 000 000 більший за максимум `int` (2 147 483 647).

Clang із Visual Studio має і runtime UBSan, тому додатково зібрано варіант із повідомленням:

```powershell
clang++ -std=c++17 -g -O0 -fsanitize=undefined -fno-sanitize-recover=undefined main.cpp job.cpp planner.cpp report.cpp diagnostics.cpp -o print_queue_ubsan_rt.exe
.\print_queue_ubsan_rt.exe bulk
```

До виправлення (шлях до файлу скорочено):

```
report.cpp:23:46: runtime error: signed integer overflow: 3200 * 1000000 cannot be represented in type 'int'
SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior report.cpp:23:46
```

і код завершення 1.

Після виправлення обидві збірки `bulk` завершуються з кодом 0 і друкують правильний звіт: `Job 301 | sheets=3200 | cost_micros=3200000000`, `Total cost (micro-UAH): 3204000000`. Тести, зібрані з `-fsanitize=undefined`, теж проходять без повідомлень.

## Фінальна перевірка

```powershell
cl /nologo /std:c++17 /EHsc /Zi /Od /W4 tests.cpp job.cpp planner.cpp report.cpp diagnostics.cpp /Fe:tests.exe
.\tests.exe
```

Результат: `All checks passed`, код завершення 0. Збірка обох програм з `/W4` без попереджень. Сценарії після виправлень:

- `demo`: 101 і 102 заплановані, `Invalid: 103`, 8 аркушів, лишилось 2, вартість 1600000.
- `busy`: 202 і 204 заплановані, `Deferred: 201 203`, 5 аркушів, лишилось 3, вартість 1000000.
- `bulk`: 301 і 302 заплановані, 3204 аркуші, лишилось 796, вартість 3204000000.

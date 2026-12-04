# Конвертація директивності за допомогою ШІ

## Конвертація через агента

Передай вхідний файл або каталог WAV ШІ-агенту з доступом до локального термінала чи виконання коду. Підійдуть Claude Code, Codex, Cursor або ChatGPT із Code Interpreter, якщо його середовище має доступ до пакета для своєї платформи й може його запустити. Агент запускає `verbdir_tool` або `verbdir-converter.sh`, перевіряє результат через `--validate` і повертає файл. Конвертер підбирає дійсні сферичні гармоніки за вимірюваннями в різних напрямках методом зважених найменших квадратів із регуляризацією Тихонова. Чат-ШІ без виконання коду не може надійно виконати підбір чи запустити валідатор.

## Що містить .verbdir

- Перший непорожній рядок після пропуску коментарів має бути `VERBDIR 1`. Рядки, що починаються з `#` після обрізання пробільних символів, вважаються коментарями. Ліміт файлу — 65 536 байтів.
- Обов’язковий `id` — один токен на 1–64 символи, складений з ASCII-літер, цифр, підкреслень, дефісів або крапок. Ідентифікатор `none` зарезервовано. Обов’язковий `name` займає 1–128 байтів після обрізання пробільних символів.
- Необов’язкові метадані — `category` (1–64 байти), `license` (1–128 байтів), `attribution` (до 512 байтів) і `model` (`0` або `1`, де `1` позначає аналітичну модель). Текстові значення займають решту рядка, а пробільні символи на початку й у кінці обрізаються.
- `order N` задає максимальний ступінь сферичних гармонік від 0 до 8 і має передувати рядкам `band`. Порядок 0 має один незалежний від напрямку коефіцієнт на смугу. Для порядку `N` є `(N+1)^2` дійсних коефіцієнтів SH у порядку ACN.
- `bands 125 250 500 1000 2000 4000 8000` перелічує центральні частоти семи октавних смуг у герцах. Кожна має один рядок `band <Hz> <коефіцієнти>`. Конвертер записує частоти, а парсер також приймає індекси 0–6. Кожен коефіцієнт має бути скінченним і не перевищувати 1 000 000 за модулем.
- Під час завантаження Verb Room нормує підсилення по напрямках у кожній смузі до одиничного середнього квадрата по сфері після обмеження значень підсилення. Валідатор використовує той самий парсер і відхиляє профілі, які не вдається нормувати або в яких бракує додатного випромінювання.

## Підготовка вхідних даних

- **CSV.** Задай один напрямок на рядок у порядку `azimuth_deg,elevation_deg,125,250,500,1000,2000,4000,8000`. Конвертер читає стовпці за позиціями. Допустимі роздільники — коми, крапки з комою та пробільні символи. Якщо додаєш заголовок, постав його фізично першим рядком. Значення смуг за замовчуванням — скінченні лінійні амплітуди. Для амплітудних дБ використовуй `--db`, щоб застосувати перетворення `10^(dB/20)`.
- **Напрямки.** Використовуй систему координат відносно джерела з +x уперед, +y ліворуч і +z угору. Азимут 0° спрямований уперед, додатний азимут — ліворуч, а додатний кут піднесення — угору. Якщо азимут вхідних даних зростає за годинниковою стрілкою, використовуй `--clockwise-azimuth`. Для порядку `N` потрібні щонайменше `(N+1)^2` відліків, розподілених по сфері.
- **SOFA та WAV.** SOFA має бути у форматі HDF5 і потребує Python 3 з `numpy` та `h5py`. Координати відносно джерела вже мають бути в потрібній системі. Конвертер не застосовує перетворення SOFA SourceView чи SourceUp. Для каталогу WAV додай `elevation` і `azimuth` з відповідними кутами в назву кожного файлу, як у `Calibrated_IR_elevation_-10_azimuth_125.wav`. Налаштування й запуск на різних платформах описано в [інструкції конвертера](../tools/VerbDirConverter.md).

## Перевірка на прикладі CSV з пакета

Виконай ці команди в PowerShell з кореня розпакованого Windows-пакета. Шість синтетичних напрямків дають змогу використати порядок 1. Приклад поширюється за CC0-1.0.

```powershell
.\tools\verbdir_tool.exe --csv .\tools\examples\example_directivity.csv -o .\example_directivity.verbdir --id example_directivity --name "Example Directivity" --order 1 --license CC0-1.0
.\tools\verbdir_tool.exe --validate .\example_directivity.verbdir
(Get-Item .\example_directivity.verbdir).Length
```

## Промпт для агента

> Convert the input I give you into a validated Verb Room `.verbdir` file. Find my extracted Verb Room package and its complete `tools/` folder. Identify whether the input is CSV, HDF5 SOFA, or a directory of directional WAV impulse responses. Use the matching input mode in `verbdir_tool` or the platform's `verbdir-converter.sh` wrapper and choose an SH order supported by the sampling. For SOFA, check Python 3, numpy and h5py. Ask for my explicit consent before setting up the Python environment or installing packages. Preserve the source files and write to a new output path. Do not fabricate measurements or SH coefficients. Set license and attribution only from the source documentation, and do not publish third-party data without the required license. After conversion, run the converter's `--validate` mode on the output and count its bytes. If conversion or validation fails, report the exact error and inspect the input format and fit settings. Ask me for corrected data if needed. Deliver a profile only after validation succeeds. Return the file and report its byte count, ID, name and SH order, then tell me how to load it under Instrument → Load .verbdir file… in Verb Room.

## Якщо дані чужі

Ти відповідаєш за перевірку ліцензії вихідних вимірювань і дотримання її умов для похідних профілів, зокрема щодо атрибуції та розповсюдження. [THIRD_PARTY_DIRECTIVITY.md](../THIRD_PARTY_DIRECTIVITY.md) — приклад атрибуції вимірювань, які вже постачаються з Verb Room.

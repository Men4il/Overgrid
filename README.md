# Overgrid (GridOverlay v3.0 Native)

Высокопроизводительный системный оверлей поверх приложений Windows (**C++23 + Direct3D 11 + Direct2D 1.3 + DirectWrite + DirectComposition + Win32/DWM**) с гибкой сеткой/доской окон, мультидосками, органичной панелью, сросшейся с краем экрана, плавными GPU-анимациями и нативной системой плагинов.

## Ключевые преимущества архитектуры v3.0

| Метрика | Показатель v3.0 Native |
|---|---:|
| Размер `GridOverlay.exe` | **~1.0 МБ** (в 71× меньше WPF v2.5) |
| Portable-архив (exe + SDK + 3 плагина) | **~686 КБ** |
| CPU в простое | **0.0%** (demand-driven ~125 Гц цикл анимаций, полностью засыпает в простое) |
| Память (Private Bytes) | **~21 МБ** (с активным D3D11/D2D/DirectComposition) |
| Композитинг прозрачности | **`WS_EX_NOREDIRECTIONBITMAP` + DirectComposition** (zero-copy в DWM) |
| Позиционирование окон | **Атомарный `BeginDeferWindowPos` + `SWP_ASYNCWINDOWPOS`** |
| Отслеживание окон | **Точечный Per-PID `SetWinEventHook`** |
| Плавающие контролы ячеек | **1 единый GPU-слой (`TileChromeWindow` + `WM_NCHITTEST`)** |

## Структура проекта

```text
Overgrid/
├── CMakeLists.txt                  # C++23 CMake + Ninja сборка (MSVC)
├── assets/
│   ├── Overgrid.ico                # Встроенная иконка приложения и трея
│   └── Overgrid.png
├── sdk/
│   └── overgrid_plugin_sdk.h       # Публичный C ABI SDK v3 для плагинов (C/C++/Rust/Zig)
├── src/
│   ├── main.cpp                    # SingleInstance, SafeMode, Crash Guard
│   ├── app.hpp / app.cpp           # Главный контроллер, трей, хоткеи, 125Hz VSync-аниматор
│   ├── core/                       # JSON, модели, debounced atomic ConfigStore, MonitorCache, ThemePalette
│   ├── render/                     # D3D11 + DXGI Flip-Model + Direct2D 1.3 + DirectComposition + Edge-Fused Path
│   ├── dock/                       # WindowDockManager (DeferWindowPos + per-PID hooks), DwmThumbnail, Space+Drag
│   ├── widgets/                    # Event-driven CoreAudio WASAPI, Media, Notes, Timer
│   ├── ui/                         # OverlayWindow, Unified TileChrome, 4-Side Edge-Fused DockBar, Toasts, Popups
│   └── plugins/                    # HookPipeline (SEH Circuit Breaker) + Native/JSON PluginManager
├── plugins/
│   ├── cyber-rose-theme/           # Zero-Code тема оформления (JSON)
│   ├── aspect_clock/               # Нативный плагин: Shift 16:9 + GPU-виджет часов + бейдж
│   └── ytmusic_lite/               # Сверхлёгкий нативный контроллер YouTube Music (< 2 МБ RAM)
└── scripts/
    └── publish-native.ps1          # Сборка и упаковка portable-релиза v3.0
```

## Сборка

Требования: **Visual Studio 2022 (MSVC C++23)** с CMake + Ninja и **Windows 10/11 SDK**.

```powershell
# Собрать и упаковать portable-релиз v3.0 (результат в dist/GridOverlay-v3.0-Native-win-x64.zip)
.\scripts\publish-native.ps1 -Version 3.0

# Запустить собранный бинарник
.\build-release\GridOverlay.exe
```

> Полная обратная совместимость с настройками `%APPDATA%\GridOverlay\config.json` (включая v1→v2 миграцию), мьютексом одного экземпляра и Zero-Code темами `.goplugin`.

## Возможности

- **Панель, сросшаяся с краем экрана (4 стороны + автоскрытие)**: единый органичный Direct2D-контур с вогнутыми «ушками», плавно переходящими в край монитора (Верх / Низ / Лево / Право), плавное выдвижение из-за рамки экрана (`QuinticEase`), плавное расширение единого контура при открытии 3 разделов («Доска», «Настройки», «Плагины») и тонкий индикатор у края экрана.
- **Плавные GPU-анимации**: открытие/закрытие оверлея (`Opacity` + мягкий масштаб), выезд/скрытие панели, раскрытие и переключение вкладок дровера, hover-подсветка краёв ресайза и капсул `⚙/✕`, вход/выход всплывающих окон и уведомлений.
- **Управление ячейками и окнами**: `Пробел + ЛКМ` (перетаскивание), `8-сторонний ресайз`, жёсткая фиксация окон внутри ячеек (`SetWindowRgn`, удержание fullscreen, нативный `DwmThumbnailHost`), мультидоски, сетка `1..10 × 1..10` со сплиттерами, свободная доска, энкоринг (`⚓`), индивидуальная прозрачность `0–100%` + click-through в скрытом HUD-режиме.
- **Встроенные виджеты**: Медиа-пульт (event-driven WASAPI), Заметки (нативный стилизованный редактор с debounced автосохранением), Таймер (секундомер + обратный отсчёт + пресеты + звук/Toast).
- **Горячие клавиши**: `Ctrl + Shift + Space` (оверлей) и `Ctrl + Shift + G` (захват активного окна) — настраиваются в «Настройки».
- **Плагины**: Zero-Code темы (`plugin.json` + `theme.json`) и нативные C ABI DLL (`sdk/overgrid_plugin_sdk.h`) с горячей загрузкой/выгрузкой, приоритетами, Drag-and-Drop установкой `.goplugin`/`.zip` и SEH Circuit Breaker.

# pay_ticket — модуль подписки / блокировки экрана

## Назначение

Модуль `components/pay_ticket` реализует механизм подписки для прошивки
`smart_ttcounterreferree`.  После первой прошивки модуль автоматически
активируется и даёт пользователю **30 дней** бесплатного использования.
По истечении этого срока часы блокируются полноэкранным UI, в котором
пользователю сообщается 4-значный код `unique_code4`, который нужно
передать разработчику вместе с уведомлением об оплате.  В ответ
пользователь получает 6-значный код `unique_code6`, который снимает
блокировку и продлевает подписку ещё на 30 дней.

Модуль работает **независимо** от существующей payment-логики
`tt_counter_app` и не мешает её NVS-структурам.

## Grace-период

После окончания оплаченного периода действует **grace-период 2 дня**.
В этот период:

- показывается тот же экран блокировки;
- кнопка **«Продолжить»** позволяет запустить часы без ввода кода;
- поле ввода остаётся доступным для ввода 6-значного кода.

После истечения grace-периода кнопка «Продолжить» не пропускает пустое
поле: показывается сообщение **«Введите 6-значный код»**.

## TT Counter не блокируется

Если в NVS записано `last_watch == WATCH_FACE_TT_COUNTER`, экран
блокировки **не показывается**.  Это сделано для того, чтобы устройство
в режиме рефери/судьи на столе продолжало работать без ручного ввода
кода.  При выходе из TT Counter в launcher `last_watch` сбрасывается, и
следующая загрузка снова проверит подписку.

## Структура компонента

```
components/pay_ticket/
├── pay_ticket.hpp        # Публичный C-compatible API
├── pay_ticket.cpp        # Логика + UI экрана блокировки
└── CMakeLists.txt        # Регистрация компонента с WHOLE_ARCHIVE
```

## Публичный API

```cpp
void pay_ticket_init(void);
bool pay_ticket_should_block(bool *in_grace_period);
void pay_ticket_show_lock_screen(bool in_grace_period);
void pay_ticket_set_enabled(bool enabled);
bool pay_ticket_is_enabled(void);
uint16_t pay_ticket_get_unique_code4(void);
void pay_ticket_advance_period(void);
```

## Хранение данных в NVS

Namespace: `pay_ticket`
Ключ: `data_v1`

| Поле | Тип | Описание |
|------|-----|----------|
| `enabled` | `bool` | Модуль включён |
| `subscription_end` | `uint32_t` | UNIX-время окончания текущего периода |
| `period_index` | `uint8_t` | Индекс текущего 4-значного кода (0..10) |
| `unique_code4[11]` | `uint16_t[11]` | Массив 4-значных кодов |
| `amount[32]` | `char[32]` | Сумма к оплате |
| `phone[32]` | `char[32]` | Телефон для перевода |
| `email[64]` | `char[64]` | Email/WhatsApp для уведомления |
| `failed_attempts` | `uint8_t` | Счётчик неудачных попыток |
| `lockout_until` | `uint32_t` | UNIX-время окончания блокировки ввода |
| `lockout_minutes` | `uint32_t` | Текущая длительность lockout (удваивается) |

Дефолтные значения при первой прошивке:

- `enabled = true`
- `subscription_end = now + 30 дней`
- `amount = "1000"`
- `phone = "+7-926-3740130"`
- `email = "ftor2000@gmail.com"`
- `unique_code4[]` — случайные 4-значные числа

## Вычисление 6-значного кода

Формула идентична той, что указана в `credentials.txt`:

```cpp
uint32_t compute_code6(uint16_t code4)
{
    double f = 0.0;
    double v = fabs(modf(sin(code4 / 1000.0) * 10.0, &f)) * 1000000.0;
    uint32_t code6 = (uint32_t)trunc(v);
    return code6 % 1000000;
}
```

## UI экрана блокировки

Экран состоит из:

1. Сообщения с суммой, телефоном, email и 4-значным кодом.  Цветные
   фрагменты реализованы через `lv_spangroup` + `lv_font_cyrillic_24`.
2. Поля ввода 6-значного кода (`lv_label`, маска из шести подчёркиваний).
3. Status label для сообщений об ошибках/успехе.
4. Цифровой клавиатуры `3×4 + C + 0 + <`:
   - цифры 0–9 вводят символы;
   - `C` — очистить всё поле;
   - `<` — стереть последний введённый символ.
5. Кнопки **«Продолжить»**, которая:
   - при пустом поле в grace-периоде пропускает блокировку;
   - при пустом поле вне grace-периода просит ввести код;
   - при 6 цифрах проверяет код и, если верно, продлевает подписку.

## Brute-force защита

После **5 неудачных попыток** подряд ввод блокируется на `N` минут:

- первый lockout: 5 минут;
- каждый следующий lockout: удвоение предыдущего времени.

Счётчик сбрасывается при успешном вводе кода.

## Интеграция в main.cpp

```cpp
#include "pay_ticket.hpp"

/* ... после bsp_display_start_with_config + show_wake_splash ... */

{
    bool grace_period = false;
    uint8_t last_watch = settings_storage::WATCH_FACE_NONE;
    settings_storage::get_last_watch_face(&last_watch);

    if (last_watch != settings_storage::WATCH_FACE_TT_COUNTER &&
        pay_ticket_should_block(&grace_period)) {
        ESP_LOGI("Main", "PayTicket: subscription expired, showing lock screen (grace=%d)", grace_period);
        pay_ticket_show_lock_screen(grace_period);
    }
}
```

## Важные правила разработки

1. **Экран блокировки создаётся только из LVGL task.**
   Нельзя вызывать `lv_timer_handler()` из `app_main`, если уже работает
   фоновый `taskLVGL`.  Поэтому `pay_ticket_show_lock_screen()` создаёт
   LVGL timer, который внутри LVGL task вызывает
   `pay_ticket_lock_screen_run()`.

2. **Не удалять экран блокировки из event callback.**
   После разблокировки `finish_lock_screen()` только даёт семафор и
   очищает ссылки на UI-виджеты.  Brookesia Phone, стартующая после
   разблокировки, сама заменит активный screen.

3. **Кириллический шрифт `lv_font_cyrillic_24`.**
   Все текстовые элементы с русским языком должны использовать этот шрифт,
   иначе LVGL пишет `lv_draw_letter: glyph dsc. not found`.

4. **CMake.**
   Компонент `pay_ticket` должен быть зарегистрирован с `WHOLE_ARCHIVE`,
   чтобы его C-символы не были выброшены линковщиком.

## Отладка

Полезные логи:

```
I (2274) PayTicket: Loaded subscription_end=1791025178 period=0 enabled=1
I (2274) Main: PayTicket: subscription expired, showing lock screen (grace=1)
```

Для тестирования можно вызвать `pay_ticket_advance_period()` или
изменить `subscription_end` вручную через NVS-утилиты.

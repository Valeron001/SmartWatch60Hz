# pay_ticket — модуль подписки / блокировки экрана

## Назначение

Модуль реализует механизм подписки для прошивки `smartwatch_60hz` (Uni UI).
При первом запуске («чистый» NVS namespace `pay_ticket`) открывается скрытый
экран первичной настройки: устройство можно сразу пометить как **полностью
оплаченное** либо задать **рассрочку** (общая сумма, первый взнос, число
периодов).  После сохранения экран настройки больше никогда не показывается.

В режиме рассрочки первый период длится **30 дней**.  По истечении срока часы
блокируются полноэкранным UI, в котором пользователю сообщается 4-значный код
`unique_code4`, который нужно передать разработчику вместе с уведомлением об
оплате.  В ответ пользователь получает 6-значный код `unique_code6`, который
снимает блокировку и продлевает подписку ещё на 30 дней.

Модуль портирован один-в-один из Brookesia-прошивки.  Логика, NVS-структура,
формулы кодов, grace-период и brute-force защита идентичны оригиналу.  Так как
в этой прошивке нет LVGL, экраны отрисованы средствами Uni UI (`UiBuilder`),
а не LVGL.

## Структура

```
components/pay_ticket/
├── pay_ticket.hpp        # Публичный C-compatible API + UI-геттеры
├── pay_ticket.cpp        # Состояние подписки, NVS, проверка кодов
└── CMakeLists.txt        # WHOLE_ARCHIVE, как в Brookesia

components/uni_ui/apps/
├── app_payticket.cpp        # Экран блокировки (клавиатура, ввод, статус)
└── app_payticket_setup.cpp  # Скрытая первичная настройка (только пустой NVS)
```

Интеграция выполнена в `uni_ui.cpp`:

- `uni_ui_begin()` после инициализации NVS и RTC проверяет
  `pay_ticket_provisioning_needed()`;
- если данных нет — активируется системный экран `UI_SCREEN_SETUP`;
- если данные есть — вызываются `pay_ticket_init()` и
  `pay_ticket_should_block()`, при необходимости активируется
  `UI_SCREEN_LOCK`;
- оба системных экрана перекрывают watch face, launcher и все приложения,
  touch-события обрабатываются только их клавиатурой/кнопками.

## Скрытая первичная настройка

Экран `UI_SCREEN_SETUP` существует только пока в NVS нет валидного blob
`pay_ticket/data_v1`.  В лаунчере его нет, PIN не требуется.  Варианты:

1. **«Оплачено полностью»** — после подтверждения создаётся blob с
   `enabled = false`, блокировка отключается навсегда.
2. **«Рассрочка»** — поля «Общая сумма», «Первый взнос», «Периодов (30 дн.)».
   Ввод цифровой клавиатурой, выбранное поле подсвечивается; внизу
   показывается расчётный взнос:
   `(full - first) / (periods - 1)`.  Кнопка «Сохранить» создаёт blob с
   `enabled = true`, `subscription_end = now + 30 дней` и новыми 4-значными
   кодами.
3. **«Отложить»** — ничего не записывается, устройство работает без
   блокировки до выключения; при следующей загрузке экран появится снова.

Если blob уже существует (в том числе данные от Brookesia-прошивки),
provisioning **не выводится** — изменить параметры можно только стиранием
NVS/прошивки.  Поэтому устройство должно быть настроено продавцом до продажи:
на «чистом» устройстве пользователь, выбрав «Оплачено полностью», отключит
подписку.

## Grace-период

После окончания оплаченного периода действует **grace-период 2 дня**:

- показывается тот же экран блокировки;
- кнопка **«Продолжить»** позволяет запустить часы без ввода кода;
- поле ввода остаётся доступным для ввода 6-значного кода.

После истечения grace-периода кнопка «Продолжить» не пропускает пустое
поле: показывается сообщение **«Введите 6-значный код»**.

## TT Counter не блокируется

Если последним активным приложением был TT Counter, экран блокировки не
показывается.  Это позволяет использовать устройство как рефери на столе без
ручного ввода кода.  Состояние хранится в NVS namespace `uni_ui`:

- `screen` — тип экрана (0 watch, 1 launcher, 2 app);
- `app_id` — строковый id приложения из `UI_APPS` (например, `ttcounter`).

При выходе из TT Counter в launcher состояние перезаписывается, и следующая
загрузка снова проверяет подписку.

## Публичный API

```cpp
void pay_ticket_init(void);
bool pay_ticket_should_block(bool *in_grace_period);
void pay_ticket_show_lock_screen(bool in_grace_period);   // запрос, не блокирует
void pay_ticket_lock_screen_run(bool in_grace_period);    // совместимость
bool pay_ticket_take_lock_request(bool *in_grace_period);

void pay_ticket_set_enabled(bool enabled);
bool pay_ticket_is_enabled(void);
uint16_t pay_ticket_get_unique_code4(void);
void pay_ticket_advance_period(void);
void pay_ticket_set_financial_params(uint32_t full_amount,
                                     uint32_t first_payment,
                                     uint8_t period_count);

bool pay_ticket_provisioning_needed(void);      /* read-only, без создания NVS */
void pay_ticket_get_defaults(uint32_t *full_amount,
                             uint32_t *first_payment,
                             uint8_t *period_count);
bool pay_ticket_provision_paid(void);
bool pay_ticket_provision_subscription(uint32_t full_amount,
                                       uint32_t first_payment,
                                       uint8_t period_count);

void pay_ticket_get_info(pay_ticket_info_t *out);
pay_ticket_code_result_t pay_ticket_try_code(uint32_t code6);
bool pay_ticket_lockout_remaining(uint32_t *remaining_seconds);
uint8_t pay_ticket_attempts_left(void);
```

`pay_ticket_try_code()` возвращает `PAY_TICKET_CODE_INVALID`,
`PAY_TICKET_CODE_OK` или `PAY_TICKET_CODE_SUPER`.  Функция используется
экраном блокировки в Uni UI.

## Хранение данных в NVS

Namespace: `pay_ticket`
Ключ: `data_v1`

| Поле | Тип | Описание |
|------|-----|----------|
| `enabled` | `bool` | Модуль включён |
| `subscription_end` | `uint32_t` | UNIX-время окончания текущего периода |
| `period_index` | `uint8_t` | Индекс текущего 4-значного кода |
| `period_count` | `uint8_t` | Всего периодов до полной оплаты (до 16) |
| `unique_code4[16]` | `uint16_t[16]` | Массив 4-значных кодов |
| `full_amount` | `uint32_t` | Полная стоимость устройства |
| `first_payment` | `uint32_t` | Первый взнос F1 |
| `amount[32]` | `char[32]` | Сумма к оплате |
| `phone[32]` | `char[32]` | Телефон для перевода |
| `email[64]` | `char[64]` | Email/WhatsApp для уведомления |
| `failed_attempts` | `uint8_t` | Счётчик неудачных попыток |
| `lockout_until` | `uint32_t` | UNIX-время окончания блокировки ввода |
| `lockout_minutes` | `uint32_t` | Текущая длительность lockout (удваивается) |

Дефолтные значения при первой прошивке:

- `enabled = true` (константа `PAY_TICKET_MODULE_ENABLED`);
- `subscription_end = now + 30 дней`;
- `full_amount = 7000`, `first_payment = 2500`, `period_count = 10`;
- месячный взнос = `(full_amount - first_payment) / (period_count - 1)`;
- `phone = "+7-926-3740130"`, `email = "ftor2000@gmail.com"`;
- `unique_code4[]` — случайные 4-значные числа.

## Вычисление 6-значного кода

Формула идентична Brookesia:

```cpp
uint32_t compute_code6(uint16_t code4)
{
    double f = 0.0;
    double v = fabs(modf(sin(code4 / 1000.0) * 10.0, &f)) * 1000000.0;
    uint32_t code6 = (uint32_t)trunc(v);
    return code6 % 1000000;
}
```

Супер-код (полная разблокировка) вычисляется из MAC-адреса Wi-Fi STA:

```cpp
sum = mac[0] + ... + mac[5];
code6 = trunc(fabs(modf(sin(sum / 1000.0) * 10.0, &f)) * 1000000.0) % 1000000;
```

## UI экрана блокировки

Экран (410×502, поверх всего) состоит из:

1. Сообщения с периодом, взносом, телефоном, email и 4-значным кодом.
   Шрифты: `uni_font_cyr24` для русского текста,
   `uni_font_montserrat_40` для 4-значного кода.
2. Поля ввода 6-значного кода (маска из шести подчёркиваний).
3. Status label для ошибок/успеха.
4. Цифровой клавиатуры `1–9 / C, 0, <` (`uni_font_montserrat_24`):
   - цифры вводят символы;
   - `C` — очистить всё поле;
   - `<` — стереть последний символ.
5. Зелёной кнопки **«Продолжить»**.

Позиции повторяют Brookesia: сообщение сверху, ввод и статус по центру,
кнопка «Продолжить» над клавиатурой, клавиатура 320×180 внизу.

## Brute-force защита

После **5 неудачных попыток** подряд ввод блокируется на `N` минут:

- первый lockout: 5 минут;
- каждый следующий lockout: удвоение предыдущего времени.

Счётчик сбрасывается при успешном вводе кода.

## Idle sleep

Как и в Brookesia, экран блокировки не висит включённым бесконечно:

- 45 секунд без касаний — подсветка выключается и включается light sleep
  с пробуждением по POWER/BOOT/касанию;
- если за 60 секунд никто не разбудил устройство по POWER или касанию
  (пробуждение по таймеру либо по BOOT), выполняется PMU shutdown.

## Важные правила разработки

1. **Экран блокировки рисуется только из задачи Uni UI.**
   `ui_payticket_layout()` вызывается из `ui_frame_task`; при изменении ввода
   `uni_app_request_redraw()` помечает кадр грязным.
2. **Не удалять экран из event callback.**  При разблокировке
   `ui_set_screen(UI_SCREEN_WATCH/LAUNCHER)` просто заменяет системный экран.
3. **Кириллический шрифт `uni_font_cyr24`.**
   Все текстовые элементы с русским языком должны использовать этот шрифт.
4. **CMake.**  Компонент `pay_ticket` регистрируется с `WHOLE_ARCHIVE`.
5. **NVS namespace `pay_ticket` не пересекается** с `uni_ui` и `storage`
   (старая payment-логика TT Counter).

## Отладка

Полезные логи:

```
I (2274) PayTicket: Loaded subscription_end=1791025178 period=0 enabled=1
I (2274) UNI_UI: pay_ticket first-boot setup
I (2274) UNI_UI: pay_ticket lock screen (grace=1)
I (2274) UNI_UI: pay_ticket bypass: TT Counter was active
I (2274) PayTicket: Provisioned: full=7000 first=2500 periods=10 amount=500
```

Проверка скрытой первичной настройки: экран показывается только при пустом
namespace `pay_ticket`.  Чтобы увидеть его на уже настроенном устройстве,
сотрите NVS/прошивку и прошейте заново (например,
`idf.py -p COM14 erase-flash`, затем `idf.py -p COM14 flash`).  Если в NVS
уже есть blob (в том числе от Brookesia-прошивки), экран не появится.

В provisioning-режиме доступны три варианта (см. раздел выше); после
«Оплачено полностью» или «Рассрочка» blob сохраняется и экран больше не
выводится.  «Отложить» ничего не пишет — экран появится после перезагрузки.

Для тестирования блокировки можно вызвать `pay_ticket_advance_period()` или
изменить `subscription_end` вручную через NVS-утилиты.  Быстрый тест:

- записать `subscription_end` в прошлое через NVS; или
- вызвать `pay_ticket_show_lock_screen(true)` из кода — Uni UI подхватит
  запрос на следующем кадре и включит экран на ходу.

Снять блокировку без оплаты для отладки можно супер-кодом (вычисляется из
MAC) или установив `enabled = false` в NVS namespace `pay_ticket`.

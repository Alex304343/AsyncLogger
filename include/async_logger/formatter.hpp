#pragma once

#include <string>

#include "async_logger/log.hpp"

namespace async_logger {

// Превращает Log в готовую строку вида:
//   [2026-12-08 14:03:05.123] [INFO] [12345] [/full/path/file.cpp:42] текст\n
// Блоки [tid], [путь:строка] и миллисекунды включаются опциями.
// Время локальное, без смещения часового пояса.
//
// Строка всегда заканчивается '\n'. Поэтому успешный результат непуст,
// а пустое тело Message однозначно означает сбой форматирования.
//
// При color == true строка оборачивается в ANSI-последовательности по уровню:
//   Debug 90, Warning 33, Error 31, Fatal 1;31, Info без цвета.
// Сброс цвета стоит перед '\n'. Форматтер не знает, куда попадёт строка, поэтому
// отвечает за включение цвета пользователь: для не-терминала (файл, пайп)
// color должен быть false. Для консоли подходит SupportsColor() из console_sink.hpp.
//
// Объект не хранит изменяемого состояния, поэтому format() можно вызывать
// одновременно из нескольких потоков (шифтеров) без синхронизации.
class Formatter final {
public:
    explicit Formatter(bool show_thread_id = true, bool show_location = true,
                       bool show_millis = true, bool color = false) noexcept
        : show_thread_id_(show_thread_id),
          show_location_(show_location),
          show_millis_(show_millis),
          color_(color) {}

    // Дописывает отформатированную запись в конец out (содержимое out не затирается).
    // Может бросить std::bad_alloc при росте out. Гарантия строгая: при исключении
    // out возвращается к исходному размеру.
    void format(const Log& log, std::string& out) const;

private:
    bool show_thread_id_;
    bool show_location_;
    bool show_millis_;
    bool color_;  // включать ANSI-цвет по уровню записи
};

}  // namespace async_logger
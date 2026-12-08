#pragma once

#include <string>

#include "async_logger/log.hpp"

namespace async_logger {

// Превращает Log в строку вида:
//   [2026-12-08 14:03:05.123] [INFO] [12345] [/full/path/file.cpp:42] текст
// Блоки [tid], [путь:строка] и миллисекунды включаются опциями.
// Время локальное, без смещения часового пояса. Символ конца строки и цвет не добавляются:
// это зона ответственности sink-а.
//
// Объект не хранит изменяемого состояния, поэтому format() можно вызывать
// одновременно из нескольких потоков (шифтеров) без синхронизации.
class Formatter final {
public:
    Formatter(bool show_thread_id = true, bool show_location = true, bool show_millis = true) noexcept
        : show_thread_id_(show_thread_id),
          show_location_(show_location),
          show_millis_(show_millis) {}

    // Дописывает отформатированную запись в конец out (содержимое out не затирается).
    // Может бросить std::bad_alloc при росте out. Гарантия строгая: при исключении
    // out возвращается к исходному размеру.
    void format(const Log& log, std::string& out) const;

private:
    bool show_thread_id_;
    bool show_location_;
    bool show_millis_;
};

}  // namespace async_logger
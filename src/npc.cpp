#include "npc.h"
#include "constants.h"
#include <shared_mutex>

// Конструктор: инициализация полей NPC
NPC::NPC(Type t, int _x, int _y, const std::string& _name) 
    : type(t), x(_x), y(_y), name(_name) {}

// Конструктор из потока: загрузка состояния из istream
NPC::NPC(Type t, std::istream &is) : type(t) {
    is >> x >> y >> name;
}

// Подписка на наблюдателя: добавляем в вектор observers
void NPC::subscribe(std::shared_ptr<IFightObserver> observer) {
    std::lock_guard<std::shared_mutex> lock(mutex);  // Эксклюзивная блокировка
    observers.push_back(observer);
}

// Уведомление наблюдателей о результате боя
void NPC::fight_notify(const std::shared_ptr<NPC> defender, bool win) {
    std::shared_lock<std::shared_mutex> lock(mutex);  // Совместная блокировка (чтение)
    for (auto &o : observers) {
        o->on_fight(shared_from_this(), defender, win);
    }
}

// Проверка близости к другому NPC (евклидово расстояние)
bool NPC::is_close(const std::shared_ptr<NPC> &other, size_t distance) const {
    // Откладываем блокировку для предотвращения deadlock
    std::shared_lock<std::shared_mutex> lock1(mutex, std::defer_lock);
    std::shared_lock<std::shared_mutex> lock2(other->mutex, std::defer_lock);
    std::lock(lock1, lock2);  // Атомарно блокируем оба мьютекса
    
    // Вычисляем квадрат расстояния (без sqrt для оптимизации)
    double dx = x - other->x;
    double dy = y - other->y;
    return (dx * dx + dy * dy) <= (distance * distance);
}

// Сохранение состояния NPC в поток
void NPC::save(std::ostream &os) {
    std::shared_lock<std::shared_mutex> lock(mutex);  // Совместная блокировка
    os << x << " " << y << " " << name;
}

// Перемещение NPC с проверкой максимальной дистанции и границ карты
void NPC::move(int dx, int dy, int max_distance) {
    std::lock_guard<std::shared_mutex> lock(mutex);  // Эксклюзивная блокировка
    
    // Если указана максимальная дистанция, проверяем не превышает ли вектор её
    if (max_distance > 0) {
        double distance = std::sqrt(dx*dx + dy*dy);
        if (distance > max_distance) {
            // Масштабируем вектор до максимальной дистанции
            double scale = max_distance / distance;
            dx = static_cast<int>(std::round(dx * scale));
            dy = static_cast<int>(std::round(dy * scale));
        }
    }
    
    // Применяем перемещение
    x += dx;
    y += dy;
    
    // Проверяем и корректируем границы карты
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= constants::MAP_WIDTH) x = constants::MAP_WIDTH - 1;
    if (y >= constants::MAP_HEIGHT) y = constants::MAP_HEIGHT - 1;
}

// Получение координаты X
int NPC::get_x() const {
    std::shared_lock<std::shared_mutex> lock(mutex);  // Совместная блокировка
    return x;
}

// Получение координаты Y
int NPC::get_y() const {
    std::shared_lock<std::shared_mutex> lock(mutex);  // Совместная блокировка
    return y;
}
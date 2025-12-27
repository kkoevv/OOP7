#include "GameManager.h"
#include "Visitor.h"
#include "constants.h"
#include <iostream>
#include <chrono>
#include <iomanip>
#include <algorithm>

using namespace std::chrono_literals;

// Конструктор GameManager
GameManager::GameManager() : gen(rd()) {
    std::cout << "GameManager инициализирован\n";
}

// Деструктор: вызывает stop_game для очистки ресурсов
GameManager::~GameManager() {
    stop_game();
}

// Инициализация игры: создание начальных NPC
void GameManager::initialize_game() {
    std::cout << "Инициализация игры...\n";
    stats_table.print_table();  // Печатаем таблицу характеристик
    
    // Генераторы для координат и типов NPC
    std::uniform_int_distribution<> coord(0, constants::MAP_WIDTH - 1);
    std::uniform_int_distribution<> type_dist(1, 3);
    
    int created = 0;
    // Создаем INITIAL_NPC_COUNT NPC
    for (int i = 0; i < constants::INITIAL_NPC_COUNT; ++i) {
        int x = coord(gen);  // Случайная координата X
        int y = coord(gen);  // Случайная координата Y
        auto type = static_cast<NPC::Type>(type_dist(gen));  // Случайный тип
        
        // Используем фабрику для создания NPC
        if (auto npc = factory.create(type, x, y, "")) {
            std::lock_guard<std::mutex> lock(npcs_mutex);  // Защищаем контейнер
            npcs.insert(npc);  // Добавляем NPC в set
            created++;
        }
    }
    
    std::cout << "Создано " << created << " NPC\n";
}

// Поток движения: перемещает NPC и обнаруживает столкновения
void GameManager::movement_worker() {
    // Генератор направления движения: -1, 0, 1
    std::uniform_int_distribution<> dir_dist(-1, 1);
    
    // Основной цикл потока движения
    while (game_running && !stop_requested) {
        // Интервал между движениями
        std::this_thread::sleep_for(
            std::chrono::milliseconds(constants::MOVEMENT_INTERVAL_MS)
        );
        
        // Создаем локальную копию живых NPC
        std::vector<std::shared_ptr<NPC>> npc_list;
        {
            std::lock_guard<std::mutex> lock(npcs_mutex);
            for (auto& npc : npcs) {
                if (npc->is_alive()) {  // Берем только живых
                    npc_list.push_back(npc);
                }
            }
        }
        
        // Обрабатываем каждого живого NPC
        for (auto& npc : npc_list) {
            if (!npc->is_alive()) continue;  // Дополнительная проверка
            
            // Берем дистанцию движения из таблицы
            int move_dist = stats_table.get_move_distance(npc->get_type());
            
            // Генерируем смещение по осям
            int dx = dir_dist(gen) * move_dist;
            int dy = dir_dist(gen) * move_dist;
            
            // Перемещаем NPC
            npc->move(dx, dy, move_dist);
            
            // Проверяем столкновения с другими NPC
            for (auto& other : npc_list) {
                if (other == npc || !other->is_alive()) continue;
                
                // Берем дистанцию убийства из таблицы
                int kill_dist = stats_table.get_kill_distance(npc->get_type());
                
                // Если NPC достаточно близко к другому
                if (npc->is_close(other, kill_dist)) {
                    // Добавляем задачу на бой в очередь
                    std::lock_guard<std::mutex> lock(fight_queue_mutex);
                    fight_queue.push({npc, other});
                    fight_cv.notify_one();  // Будим поток боев
                }
            }
        }
    }
}

// Поток боев: обрабатывает сражения между NPC
void GameManager::fight_worker() {
    while (game_running && !stop_requested) {
        FightTask task;
        
        // Ждем задачу из очереди
        {
            std::unique_lock<std::mutex> lock(fight_queue_mutex);
            // Ожидаем задачу или сигнал остановки
            fight_cv.wait_for(lock, 100ms, [this]() {
                return !fight_queue.empty() || stop_requested;
            });
            
            if (stop_requested) break;
            if (fight_queue.empty()) continue;
            
            // Берем задачу из очереди
            task = fight_queue.front();
            fight_queue.pop();
        }
        
        // Проверяем, что оба NPC еще живы
        if (!task.attacker->is_alive() || !task.defender->is_alive()) {
            continue;
        }
        
        // Бросаем кубики для атаки и защиты
        int attack_power = dice(gen);
        int defense_power = dice(gen);
        
        // Проверяем возможность убийства через Visitor
        auto visitor = std::make_shared<FightVisitor>(task.attacker);
        bool can_kill = task.defender->accept(visitor);
        
        // Если можно убить и атака сильнее защиты
        if (can_kill && attack_power > defense_power) {
            task.defender->die();  // Защищающийся умирает
            task.attacker->fight_notify(task.defender, true);  // Уведомляем наблюдателей
            
            // Выводим информацию о бое
            {
                std::lock_guard<std::mutex> lock(cout_mutex);
                std::cout << task.attacker->get_name() 
                          << " [" << attack_power << "] убил " 
                          << task.defender->get_name() 
                          << " [" << defense_power << "]" << std::endl;
            }
        }
    }
}

// Вывод текущего статуса игры
void GameManager::print_status() {
    std::lock_guard<std::mutex> lock(npcs_mutex);
    
    // Считаем живых NPC по типам
    int alive_count = 0;
    int bear_count = 0;
    int werewolf_count = 0;
    int rogue_count = 0;
    
    for (auto& npc : npcs) {
        if (npc->is_alive()) {
            alive_count++;
            switch (npc->get_type()) {
                case NPC::Type::Bear: bear_count++; break;
                case NPC::Type::Werewolf: werewolf_count++; break;
                case NPC::Type::Rogue: rogue_count++; break;
                case NPC::Type::Unknown: break;
            }
        }
    }
    
    // Выводим статистику
    std::lock_guard<std::mutex> cout_lock(cout_mutex);
    std::cout << "\n[Статус] Живых: " << alive_count 
              << " (Медведей: " << bear_count
              << ", Оборотней: " << werewolf_count
              << ", Разбойников: " << rogue_count << ")\n";
}

// Запуск игры
void GameManager::start_game() {
    if (game_running) return;  // Если уже запущена
    
    game_running = true;
    stop_requested = false;
    
    // Запускаем потоки движения и боев
    movement_thread = std::thread(&GameManager::movement_worker, this);
    fight_thread = std::thread(&GameManager::fight_worker, this);
    
    std::cout << "Игра началась! Длительность: " 
              << constants::GAME_DURATION_SECONDS << " секунд\n";
    
    // Основной цикл игры в главном потоке
    auto start_time = std::chrono::steady_clock::now();
    while (game_running && !stop_requested) {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - start_time);
        
        // Проверяем, не прошло ли 30 секунд
        if (elapsed.count() >= constants::GAME_DURATION_SECONDS) {
            std::cout << "Время вышло (" << elapsed.count() << " сек)! Завершение игры...\n";
            stop_requested = true;
            break;
        }
        
        // Выводим статус
        print_status();
        
        // Интервал между выводами статуса
        std::this_thread::sleep_for(
            std::chrono::milliseconds(constants::PRINT_INTERVAL_MS)
        );
    }
    
    // Останавливаем игру
    stop_game();
}

// Остановка игры
void GameManager::stop_game() {
    if (!game_running && stop_requested) return;
    
    stop_requested = true;
    game_running = false;
    
    // Будим поток боев, если он ждет
    {
        std::lock_guard<std::mutex> lock(fight_queue_mutex);
        fight_cv.notify_all();
    }
    
    // Флаг для принудительного отсоединения
    bool force_stop = false;
    
    // Ждем завершения потока движения
    if (movement_thread.joinable()) {
        auto start = std::chrono::steady_clock::now();
        movement_thread.join();
        auto end = std::chrono::steady_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
        // Здесь можно добавить логику таймаута
    }
    
    // Ждем завершения потока боев
    if (fight_thread.joinable()) {
        auto start = std::chrono::steady_clock::now();
        fight_thread.join();
        auto end = std::chrono::steady_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
        // Здесь можно добавить логику таймаута
    }
    
    // Если потоки не завершились, отсоединяем их
    if (force_stop) {
        movement_thread.detach();
        fight_thread.detach();
        std::cout << " Потоки отсоединены принудительно\n";
    }
    
    std::cout << " Игра остановлена\n";
}

// Вывод списка выживших NPC
void GameManager::print_survivors() {
    std::lock_guard<std::mutex> lock(npcs_mutex);
    
    // Считаем выживших
    int alive_count = 0;
    for (auto& npc : npcs) {
        if (npc->is_alive()) alive_count++;
    }
    
    // Выводим статистику
    std::cout << "Выжило NPC: " << alive_count << " из " << npcs.size() << "\n";
    std::cout << "\nСписок выживших:\n";
    
    // Выводим информацию о каждом выжившем
    for (auto& npc : npcs) {
        if (npc->is_alive()) {
            std::cout << "   ";
            npc->print();
        }
    }
    
    // Если никто не выжил
    if (alive_count == 0) {
        std::cout << "  (никто не выжил)\n";
    }
    
    // Завершаем программу
    std::cout << "\nПрограмма завершена. Выход...\n";
    std::exit(0);
}
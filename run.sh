#!/bin/bash

# --- НАСТРОЙКИ ---
TARGET_DISPLAY="99"
WM_BIN="./yutani"
SESSION_CONF=".yutani_session"
LOCK_FILE="/tmp/.X$TARGET_DISPLAY-lock"
SOCKET_FILE="/tmp/.X11-unix/X$TARGET_DISPLAY"

echo "=== Yutani DE Launcher ==="

# 1. Сборка проекта
if [ ! -d "build" ]; then mkdir build; fi
cd build
cmake .. > /dev/null
make -j$(nproc) > /dev/null
if [ $? -ne 0 ]; then
    echo "Ошибка компиляции! Проверь код."
    exit 1
fi
cp yutani ../
cd ..

# 2. Очистка "трупов" X-сервера
if [ -f "$LOCK_FILE" ]; then
    LPID=$(cat "$LOCK_FILE" | tr -d '[:space:]')
    if ! ps -p "$LPID" > /dev/null; then
        echo "Чистим старый lock-файл (процесс $LPID мертв)..."
        sudo rm -f "$LOCK_FILE" "$SOCKET_FILE"
    else
        echo "Дисплей :$TARGET_DISPLAY уже занят живым процессом $LPID!"
        exit 1
    fi
fi

# 3. Подготовка сессии (тестовые программы)
cat <<EOF > "$SESSION_CONF"
#!/bin/bash
# Эти программы запустятся сразу после старта X-сервера
xterm -geometry 80x24+50+50 &
xcalc -geometry +400+50 &
# Запускаем сам WM (основной процесс сессии)
$WM_BIN
EOF
chmod +x "$SESSION_CONF"

# 4. Логика запуска
if [ -z "$DISPLAY" ]; then
    echo "Запуск из TTY на :$TARGET_DISPLAY..."
    # vt$(fgconsole) сажает иксы на текущий терминал, чтобы видеть вывод yutani
    # timeout 60s - страховка от зависания
    sudo timeout 60s xinit "./$SESSION_CONF" -- ":$TARGET_DISPLAY" vt$(fgconsole) -noreset -keeptty
else
    echo "Запуск в Xephyr (окно в окне) на :$TARGET_DISPLAY..."
    if ! command -v Xephyr &> /dev/null; then
        echo "Ошибка: Xephyr не установлен. Попробуй: sudo apt install xserver-xephyr"
        rm "$SESSION_CONF"
        exit 1
    fi

    # Запускаем сервер Xephyr в фоне
    Xephyr -br -ac -noreset -screen 1280x720 ":$TARGET_DISPLAY" &
    XE_PID=$!

    # Ждем, пока сервер создаст сокет
    while [ ! -S "$SOCKET_FILE" ]; do 
        sleep 0.2
    done

    # Прокидываем дисплей и запускаем сессию
    DISPLAY=":$TARGET_DISPLAY" "./$SESSION_CONF"
    
    # После выхода из WM убиваем Xephyr
    kill $XE_PID 2>/dev/null
fi

# 5. Уборка
rm "$SESSION_CONF"
echo "Сессия завершена."
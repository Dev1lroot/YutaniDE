#!/bin/bash
# --- НАСТРОЙКИ ---
TARGET_DISPLAY="99"
WM_BIN="./yutani"
SESSION_CONF=".yutani_session"
LOCK_FILE="/tmp/.X$TARGET_DISPLAY-lock"
SOCKET_FILE="/tmp/.X11-unix/X$TARGET_DISPLAY"

export QT_QPA_PLATFORMTHEME=qt5ct
export EDITOR=nano

echo "=== Yutani DE Launcher ==="

# 1. Сборка проекта
if [ ! -d "build" ]; then mkdir build; fi
cd build
cmake .. > /dev/null
make -j$(nproc)
if [ $? -ne 0 ]; then
    echo "Ошибка компиляции! Проверь код."
    exit 1
fi
cp yutani ../
cd ..

# 2. Очистка "трупов" X-сервера
if [ -f "$LOCK_FILE" ]; then
    LPID=$(cat "$LOCK_FILE" | tr -d '[:space:]')
    if ! ps -p "$LPID" > /dev/null 2>&1; then
        echo "Чистим старый lock-файл (процесс $LPID мертв)..."
        sudo rm -f "$LOCK_FILE" "$SOCKET_FILE"
    else
        echo "Дисплей :$TARGET_DISPLAY уже занят живым процессом $LPID!"
        exit 1
    fi
fi

# 3. Подготовка сессии
cat <<EOF > "$SESSION_CONF"
#!/bin/bash
export DISPLAY=":$TARGET_DISPLAY"

# GIMP через flatpak нужен правильный DPI — прокидываем явно
export GDK_DPI_SCALE=1
export GDK_SCALE=1

# Запускаем простые приложения сразу
xterm -geometry 80x24+50+50 &
xcalc -geometry +400+50 &
xclock -geometry +400+50 &
thunar -geometry +400+500 &

# Запускаем WM в фоне, ждём пока он захватит SubstructureRedirect
$WM_BIN &
WM_PID=\$!

# Даём WM время инициализироваться перед запуском тяжёлых приложений
sleep 1

# GIMP запускаем после WM — иначе он стартует без менеджера окон
# и падает в SEGFAULT пытаясь получить геометрию дисплея
# flatpak run org.gimp.GIMP &

# Ждём завершения WM (он и есть основной процесс сессии)
wait \$WM_PID
EOF
chmod +x "$SESSION_CONF"

# 4. Логика запуска
if [ -z "$DISPLAY" ]; then
    echo "Запуск из TTY на :$TARGET_DISPLAY..."
    xinit "./$SESSION_CONF" -- ":$TARGET_DISPLAY" vt$(fgconsole) -noreset -keeptty
else
    echo "Запуск в Xephyr (окно в окне) на :$TARGET_DISPLAY..."
    if ! command -v Xephyr &> /dev/null; then
        echo "Ошибка: Xephyr не установлен. Попробуй: sudo apt install xserver-xephyr"
        rm "$SESSION_CONF"
        exit 1
    fi

    # -dpi 96 обязателен — без него GIMP получает 0 DPI и падает в SEGFAULT
    Xephyr -br -ac -noreset -screen 1920x1080 -dpi 96 ":$TARGET_DISPLAY" &
    XE_PID=$!

    # Ждём сокет (таймаут 10 секунд)
    WAITED=0
    while [ ! -S "$SOCKET_FILE" ]; do
        sleep 0.5
        WAITED=$((WAITED + 1))
        if [ $WAITED -ge 20 ]; then
            echo "Ошибка: Xephyr не запустился за 10 секунд"
            kill $XE_PID 2>/dev/null
            rm "$SESSION_CONF"
            exit 1
        fi
    done

    DISPLAY=":$TARGET_DISPLAY" "./$SESSION_CONF"

    kill $XE_PID 2>/dev/null
fi

# 5. Уборка
rm -f "$SESSION_CONF"
echo "Сессия завершена."
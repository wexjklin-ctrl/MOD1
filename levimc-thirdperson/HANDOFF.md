# Third Person Camera — HANDOFF

Цель владельца: перенести аддон dynamic-third-person-camera-v1_4 (mcpack res+beh) в клиентский мод LeviLauncher,
который заменяет режим от 3 лица. Проект: `levimc-thirdperson`, ветка `thirdperson`, workflow `thirdperson-build.yml`,
релиз `thirdperson-latest`, лог ошибок сборки: ветка `build-logs4`.

## Как работал аддон (анализ)
- beh: scripts/main.js (30 KB, @minecraft/server 1.7.0) гоняет `camera @s set dtp:dynamic_third_person ease ... pos ... rot ...` каждый тик.
  Пресет `dtp:dynamic_third_person` наследует `minecraft:free`. Нужен серверный Script API, поэтому как клиентский мод не работает.
- res: cameras/*.json, ui/hud_screen.json (прицел и подсказки через #hud_title_text_string), animations (поворот тела).
- Конфиг через стороннюю "config_loader" (scriptevent load_config_addon).

## Состояние (v0.2, коммит 8a14230, релиз thirdperson-latest, сборка успешна)
v0.1 (сдвиг штатной камеры на смещение) на тесте: вид как в оригинале, при преграде позади появляется белый куб. Значит смещение не
давало видимого эффекта -> v0.2 заменяет камеру целиком.

`CameraHook.cpp`: хук `LevelRendererPlayer::setupCamera`. Порт main.js построчно (tick() на 20 Гц): смещение камеры от угла и
скорости (advance_cam_rot), peek при приседании, прицеливание (scope 1/2), езда, follow, vertical smooth, коллизия луча
(BlockSource::clip, камера = точка удара - 1 блок), стабилизатор цели (pbt: камера смотрит в точку взгляда игрока),
динамический вид от 1 лица (замкнутое пространство: 8 лучей; камера ближе 1.5 / игрок ближе 1) -> мод переключает опцию
перспективы на 0 и обратно на 1. F5 из такого состояния уходит в вид спереди (2).
Камера = eye + offset (offset считается в тик), сглаживание ease эмулируется по кадрам. Новая view-матрица считается как
V' = V*T(P)*Rot^-1*T(-P'), конвенция (column/row) определяется на лету и пишется в лог.
Config.cpp: все опции аддона + пресеты 1..4 (таблицы из main.js), config.ini.

## Что НЕ проверено в игре / не перенесено
- Действительно ли это финальная камера кадра (если вид не изменился -> смотреть лог: "camera applied", "view matrix convention").
  Если |V*P| и |Vt*P| оба не около 0, mPosition не мировая или трансляция не в view-матрице -> нужен другой хук (InGamePlayScreen::_saveMatrices
  / камера-ECS: CameraInstructionPacket, ClientNetworkHandler::handle, CameraRegistry).
- getItemUseDuration()>0 как признак "aim", getInterpolatedPosition = уровень глаз? (в логе eye vs vanillaCamPos).
- Не перенесено: free_look (поворот тела персонажа к направлению движения, анимации аддона), прицел/подсказки (hud_screen.json),
  камера-предмет dtp:camera (свободная камера), cam_360, mainhand_fpp.

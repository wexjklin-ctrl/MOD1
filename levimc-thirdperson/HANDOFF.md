# Third Person Camera — HANDOFF

Цель владельца: перенести аддон dynamic-third-person-camera-v1_4 (mcpack res+beh) в клиентский мод LeviLauncher,
который заменяет режим от 3 лица. Проект: `levimc-thirdperson`, ветка `thirdperson`, workflow `thirdperson-build.yml`,
релиз `thirdperson-latest`, лог ошибок сборки: ветка `build-logs4`.

## Как работал аддон (анализ)
- beh: scripts/main.js (30 KB, @minecraft/server 1.7.0) гоняет `camera @s set dtp:dynamic_third_person ease ... pos ... rot ...` каждый тик.
  Пресет `dtp:dynamic_third_person` наследует `minecraft:free`. Нужен серверный Script API, поэтому как клиентский мод не работает.
- res: cameras/*.json, ui/hud_screen.json (прицел и подсказки через #hud_title_text_string), animations (поворот тела).
- Конфиг через стороннюю "config_loader" (scriptevent load_config_addon).

## Как сделано сейчас (v0.1)
`CameraHook.cpp`: LL_TYPE_STATIC_HOOK на `CameraRegistry::_applyPresetValues(index, entity, CameraPreset const&, Experiments const&)`.
Для `minecraft:third_person` подменяются mRadius, mViewOffset, mEntityOffset из `config.ini`. Имена всех применяемых пресетов
пишутся в лог мода (первые 64) — проверить, что хук срабатывает и как называется пресет.

## Не проверено в игре (сборка и работа)
1. Собирается ли (смотреть Actions / build-logs4/errors.txt).
2. Срабатывает ли хук и имя пресета именно `minecraft:third_person`.
3. Применяются ли значения (radius/view_offset) к уже созданной камере, или пресеты применяются только один раз при загрузке.

## Идеи следующих шагов (динамика из аддона)
- Компоненты камеры (ECS): `MinecraftCamera::CameraOffsetComponent`, `CameraOrbitComponent`, `CameraThirdPersonBoomComponent`,
  `CameraAvoidanceComponent`, `CameraComponent` (mPosition/mOrientation). Править их каждый кадр через хук системы камеры.
- `VanillaCameraAPI::$getPlayerViewPerspectiveOption` — подмена текущего режима (FirstPerson/ThirdPerson/ThirdPersonFront).
- `SeatThirdPersonCameraRadiusOverrideComponent` — радиус при езде.

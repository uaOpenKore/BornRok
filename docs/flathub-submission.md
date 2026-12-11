# Публикация BornRok на Flathub

> **ВАЖНО (2026-12-11).** Правила Flathub (Generative AI policy + AGENTS.md в flathub/flathub) запрещают
> манифесты, написанные/отредактированные ИИ (даже с раскрытием), а также тексты PR, комментарии и ответы
> ревьюерам от ИИ. Манифест ниже подготовлен Claude, поэтому **подавать его в Flathub нельзя**: для Flathub
> манифест и PR человек пишет сам, а AI-код клиента раскрывается в чек-листе. Наш файл остаётся для своей
> сборки/своего Flatpak-репо. Политика: https://docs.flathub.org/docs/for-app-authors/requirements#generative-ai-policy

Flathub — публичный магазин Flatpak. После публикации клиент ставится командой
`flatpak install flathub com.bornrok.BornRok`, обновляется через `flatpak update`.

## Модель: Flathub собирает из исходников

Репозиторий `uaOpenKore/BornRok` публичный (GPL-3), поэтому Flathub сам собирает клиент на своих
серверах по манифесту `packaging/flatpak/flathub/com.bornrok.BornRok.yml` (S. 2026-12-11: «можно сделать,
чтобы они сами собирали?»). Свои бинари, sha256 и хостинг не нужны. Прежняя модель extra-data
(бинарь с bornrok.com) снята: она была для закрытого репо.

- На сборщиках Flathub нет сети: всё, что не входит в Freedesktop SDK 26.08, собирается отдельным модулем
  манифеста. В SDK есть SDL3, curl, HarfBuzz, libvorbis, libwebp, zstd, zlib. Модулем идёт только bgfx 1.175
  (bgfx.cmake, та же версия, что `vcpkg-ports/bgfx`) вместе с shaderc/bin2c для шейдеров.
- CMake находит curl/HarfBuzz/vorbis и без vcpkg (CONFIG, затем FindCURL / pkg-config).
- Игровые данные качает встроенный патчер в `~/.var/app/com.bornrok.BornRok/data/uaro/client`.
  Метка `bornrok-userdata.txt` рядом с exe запрещает патчеру обновлять сам exe (его обновляет Flathub).
- Окно открывается через X11/XWayland (`--socket=x11`).

## Релиз

1. Тег версии в git: `git tag v0.0.N.0 && git push origin v0.0.N.0`.
2. В манифесте: `tag:` и `commit:` (полный хэш коммита тега). После публикации это делает бот Flathub
   (flatpak-external-data-checker по `x-checker-data`): он сам открывает PR в `flathub/com.bornrok.BornRok`,
   остаётся нажать Merge.

## Подача (один раз, аккаунт S. на GitHub)

1. Форк `github.com/flathub/flathub`, **сняв** галку «Copy the master branch only».
2. В форке ветка от `new-pr`. В неё файл `com.bornrok.BornRok.yml` (из `packaging/flatpak/flathub/`).
   Desktop, metainfo и иконки берутся из нашего репо при сборке, отдельно их класть не надо.
3. PR в ветку **`new-pr`**, заголовок `Add com.bornrok.BornRok`.
4. Ответы ревьюерам — только сам, без ИИ (правила Flathub). После мержа принять приглашение в `flathub/com.bornrok.BornRok`.

## Домен

ID `com.bornrok.BornRok` завязан на bornrok.com. Сейчас домен редиректит на uaro.kiev.ua — это можно, но
путь `/.well-known/org.flathub.VerifiedApps.txt` должен отдавать файл напрямую (код выдаёт flathub.org в
кабинете разработчика после мержа, кнопка Verify).

## Скриншоты

Flathub требует минимум один скриншот по публичному https. Картинки кладём в репо, ссылки в
`packaging/flatpak/com.bornrok.BornRok.metainfo.xml` ведут на raw.githubusercontent.com.

## Проверка локально

```
flatpak install --user flathub org.freedesktop.Sdk//26.08 org.freedesktop.Platform//26.08
flatpak-builder --user --force-clean --install-deps-from=flathub build/flathub-test \
  packaging/flatpak/flathub/com.bornrok.BornRok.yml
appstreamcli validate packaging/flatpak/com.bornrok.BornRok.metainfo.xml
```

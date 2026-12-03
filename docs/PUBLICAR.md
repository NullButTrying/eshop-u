# Publicar eShop-U en internet (Cloudflare)

La tienda es un sitio **estático**: la carpeta `shop/` tal cual. Todo lo que necesita la consola
(Mii, música, descargas a la SD) lo hace el plugin v12 dentro de la eShop, así que el sitio
público no necesita la PC ni ningún servidor propio.

## Opción gratis sin dominio: surge.sh

Los subdominios `*.surge.sh` se sirven por HTTP simple (sin redirigir a HTTPS), así que la eShop
los abre directamente. Es gratis y no necesita dominio propio.

1. Instala Node.js (https://nodejs.org).
2. Desde la carpeta del proyecto, en PowerShell: `npx surge ./shop eshopu.surge.sh`
   (la primera vez pide correo y contraseña para crear tu cuenta de surge; elige otro nombre
   si `eshopu` ya está tomado, máximo 28 caracteres).
3. En `sd:/wiiu/eshop-u.ini` de cada consola: `host=eshopu.surge.sh` y `port=80`.
4. Para actualizar la tienda, repite el paso 2.

Otras opciones gratis: un subdominio gratuito (eu.org o is-a.dev) apuntado a GitHub Pages
con "Enforce HTTPS" desactivado.

## Con dominio propio (Cloudflare)

- La eShop de Wii U no entiende el HTTPS moderno: la tienda debe servirse por **HTTP simple**.
- `*.github.io` y `*.pages.dev` siempre redirigen a HTTPS, así que no sirven tal cual.
- Con un dominio propio en Cloudflare se puede desactivar esa redirección.
- La URL completa `http://<dominio>/ninja/wood_index.html?` cabe en 58 caracteres:
  el dominio (con puerto, si lleva) puede tener **28 caracteres como máximo**.
  Ejemplo: `eshopu.net` o `shop.midominio.com`.

## Pasos (una sola vez)

1. **Dominio**: cómpralo (unos 10 USD/año). Puede ser en Cloudflare Registrar o en otro
   registrador y luego pasar los DNS a Cloudflare.
2. **Cuenta de Cloudflare** (gratis) y agrega el dominio.
3. **Workers & Pages → Create → Pages → Upload assets** (o conecta un repositorio de GitHub).
   - Sube el **contenido** de la carpeta `shop/` (que `catalog.json`, `ninja/`, `files/`, `img/`
     y `_headers` queden en la raíz del sitio).
4. En el proyecto de Pages: **Custom domains → Set up a custom domain** con tu dominio.
5. En el dominio: **SSL/TLS → Edge Certificates**:
   - **Always Use HTTPS: desactivado**
   - **HSTS: desactivado**
   - **Automatic HTTPS Rewrites: desactivado**
6. Prueba desde la PC que **`http://tu-dominio/catalog.json`** responde sin redirigir a https
   (en PowerShell: `curl.exe -I http://tu-dominio/catalog.json`, debe dar `200`, no `301`).

## En cada consola (tú y quien use el plugin)

En `sd:/wiiu/eshop-u.ini`:

```
server=tu-dominio
port=80
```

Y copiar `eshop-u.wps` a `sd:/wiiu/environments/aroma/plugins/`. Se necesita también Inkay
(Pretendo), que es quien deja abrir la eShop.

## Agregar programas

```
python tools/add_app.py E:\ruta\miapp.wuhb --id miapp --name "Mi App" --dest apps --icon icono.png --banner banner.png --screens cap1.png cap2.png --desc "Qué hace"
```

- `--dest apps` para `.wuhb`/`.rpx` (van a `wiiu/apps`, salen en el menú de Wii U).
- `--dest plugins` para `.wps` (van a los plugins de Aroma, cargan al reiniciar).
- El script copia el archivo a `shop/files/`, las imágenes a `shop/img/<id>/` y calcula el SHA-256
  que el plugin comprueba al descargar.
- Luego vuelve a subir la carpeta `shop/` a Cloudflare Pages.
- Publica solo homebrew propio o cuya licencia permita redistribuirlo (incluye sus créditos).

## Seguridad

- El plugin solo descarga archivos del mismo servidor configurado en `server=`, solo a
  `wiiu/apps` o a la carpeta de plugins de Aroma, solo `.wuhb`/`.rpx`/`.wps`, y verifica el SHA-256.
- Pendiente antes de publicar: el servidor local del plugin escucha en toda la red (para poder
  diagnosticar); en la versión pública debe escuchar solo en `127.0.0.1`.

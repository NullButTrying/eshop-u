# Tu propio servidor de eShop-U

Cualquiera puede alojar su propia tienda. La Wii U carga desde ese servidor la página, el catálogo, los programas, los precios y las reseñas.

## 1. Arrancar el servidor

En el PC (con Python 3), dentro de la carpeta del proyecto:

```
python server/shop_server.py          # puerto 80
python server/shop_server.py 8080     # otro puerto
```

Lo que se sirve:

| Ruta | Qué es |
|---|---|
| `shop/ninja/` | La página de la tienda (no hace falta tocarla) |
| `shop/catalog.json` | Tu catálogo: programas, precios, noticias |
| `shop/files/` | Los archivos que se descargan (`.wuhb`, `.rpx`, `.wps`) |
| `shop_cache/reviews.json` | Las reseñas que escriben los usuarios de tu tienda (se crea solo) |

Para que te conecten desde fuera de tu casa, abre el puerto en el router o usa un dominio. La conexión es HTTP normal.

## 2. Portal de administración

Con el servidor en marcha, abre **`http://localhost/admin`** en el PC del servidor.

- **Primera vez:** crea la contraseña del administrador (mínimo 8 caracteres). Solo se puede crear desde ese PC.
- **Después:** puedes entrar desde cualquier equipo de tu red, en `http://<IP del PC>/admin`.

Qué puedes hacer en el portal:

| Sección | Qué hace |
|---|---|
| Resumen | Usuarios, activos hoy, descargas, reseñas y las últimas descargas |
| Usuarios | Cada consola que abre la tienda (cuenta, Mii, IP, visitas). **Bloquear**: la tienda le muestra un aviso y no puede descargar ni escribir reseñas. Puedes bloquear también toda la consola (su IP) |
| Programas | Añadir, editar o quitar programas: subes el `.wuhb`, `.rpx` o `.wps`, el icono, el banner y las capturas. Precio, versión, categoría y destacado |
| Noticias | Publicar, editar y borrar noticias |
| Reseñas | Leer y borrar reseñas |
| Tienda | Nombre de la tienda, un aviso al abrirla (por ejemplo, mantenimiento) y cambio de contraseña |

Los cambios se guardan en `shop/catalog.json` y las consolas los ven la próxima vez que abren la tienda. Los datos de usuarios, estadísticas y la contraseña (solo su hash) están en `shop_cache/`, que nunca se publica.

## 3. Añadir programas al catálogo a mano

También puedes editar `shop/catalog.json` directamente:

Cada programa es un elemento de `"items"` en `shop/catalog.json`:

```json
{
  "id": "mi-juego",
  "name": "Mi Juego",
  "publisher": "Yo",
  "price": "$2.99",
  "description": "Un juego homebrew hecho por mí.",
  "icon": "/files/mi-juego-icon.png",
  "banner": "/files/mi-juego-banner.png",
  "download": {
    "url": "/files/mi-juego.wuhb",
    "file": "mi-juego.wuhb",
    "dest": "apps",
    "size": 1048576,
    "sha256": "…"
  }
}
```

- **`id`**: único, solo letras, números y guiones.
- **`price`**: texto como `"$2.99"`; también vale `"price_cents": 299`. Sin precio, el programa es gratis. Las compras usan el saldo simulado de la tienda: no se cobra dinero real.
- **`download.dest`**:
  - `"apps"` instala `.wuhb` o `.rpx` en `sd:/wiiu/apps`.
  - `"plugins"` instala `.wps` en la carpeta de plugins de Aroma.
- **`download.url`**: debe estar en tu propio servidor, empezando por `/`. El plugin rechaza archivos de otros sitios.
- **`download.sha256`** (opcional): la consola comprueba el archivo descargado con este valor.

Los programas de Homebrew App Store aparecen además automáticamente.

## 4. Conectar la Wii U

En la tienda, entra en **Configuración → Servidor de la tienda**:

1. Escribe la dirección (IP o dominio) y el puerto.
2. Pulsa **Conectar**.

El plugin comprueba que el servidor responde con un `catalog.json` antes de cambiar. Después lo guarda en `sd:/wiiu/eshop-u.ini` (`server=` y `port=`). Los servidores usados quedan en la lista para volver a ellos con un toque.

Si un servidor deja de funcionar y la tienda no abre, cambia `server=` en `sd:/wiiu/eshop-u.ini` desde el PC.

## Versiones y actualizaciones

Pon `"ver": "1.2"` dentro de `download`. Cuando subas una versión nueva y cambies `ver`, quien tenga la anterior verá en el inicio de la tienda el aviso "Hay N actualizaciones disponibles".

## Categorías

Añade `"category": "juegos"` a cada programa. Si quieres nombres bonitos o traducidos, añade al catálogo:

```json
"categories": [
  { "id": "juegos", "name": "Juegos", "i18n": { "en": { "name": "Games" } } },
  { "id": "herramientas", "name": "Herramientas" }
]
```

Aparecen en el inicio, bajo "Categorías de esta tienda".

## Canales homebrew (WUP)

Un canal homebrew empaquetado como WUP se instala en la memoria de la consola o en el disco USB. Así se declara en el catálogo:

```json
"download": {
  "dest": "wup",
  "dir": "micanal",
  "base": "/files/micanal/",
  "title_id": "0005000013374842",
  "files": ["title.tmd", "title.tik", "title.cert", "00000000.app", "00000000.h3", "00000001.app"],
  "ver": "1.0"
}
```

- Los archivos van en `shop/files/micanal/`. La consola los descarga en `sd:/install/micanal/` y luego los instala.
- La tienda pregunta dónde instalarlo: memoria de la consola o disco USB.
- Hace falta Mocha activo en Aroma.
- **Solo homebrew:** el plugin lee el ID del `title.tmd` y rechaza los IDs de juegos comerciales (`00050000-1xxxxx00`). Usa un ID propio, por ejemplo uno que no termine en `00`.

## Qué no hace

- No sirve para distribuir juegos comerciales: los paquetes con ID de juego comercial se rechazan.

(function () {
  var redirectForWiiU = document.body.getAttribute('data-wiiu-redirect') === '1';
  var ua = navigator.userAgent || '';
  if (redirectForWiiU && /Nintendo\s*WiiU|Nintendo Wii U/i.test(ua)) {
    location.replace('/ninja/wood_index.html' + (location.search || '') + (location.hash || ''));
    return;
  }
  var frame = document.getElementById('frame-wrap');
  function fit() {
    var scale = Math.min(window.innerWidth / 1280, window.innerHeight / 720);
    frame.style.transform = 'translate(-50%, -50%) scale(' + scale + ')';
  }
  window.addEventListener('resize', fit);
  window.addEventListener('orientationchange', fit);
  fit();
}());

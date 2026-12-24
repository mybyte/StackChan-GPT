// SPDX-License-Identifier: MIT
import * as THREE from 'three'
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js'

const { clamp, degToRad } = THREE.MathUtils
const front = { azimuth: -0.245, elevation: 0.21, zoom: 1 }
const hingeDepth = -17.85

function finishGlass(head, bezel) {
  const { position, uv } = bezel.geometry.attributes
  for (let i = 0; i < position.count; i++) {
    uv.setXY(i, .5 + position.getX(i) / 51, .5 - position.getZ(i) / 51)
  }
  const canvas = document.createElement('canvas')
  canvas.width = canvas.height = 256
  const ctx = canvas.getContext('2d')
  const gradient = ctx.createLinearGradient(36, 0, 223, 256)
  gradient.addColorStop(0, '#4d535c')
  gradient.addColorStop(.33, '#272b32')
  gradient.addColorStop(.33, '#171a20')
  gradient.addColorStop(.82, '#101217')
  gradient.addColorStop(1, '#1e2128')
  ctx.fillStyle = gradient
  ctx.fillRect(0, 0, 256, 256)
  bezel.material.color.setHex(0xffffff)
  bezel.material.map = new THREE.CanvasTexture(canvas)
  bezel.material.map.colorSpace = THREE.SRGBColorSpace

  // The CAD part contains the lens aperture only. Seat the optics behind it.
  const lens = new THREE.Mesh(new THREE.CircleGeometry(1.48, 36),
    new THREE.MeshStandardMaterial({ color: 0x080c16, roughness: .18 }))
  lens.rotation.x = -Math.PI / 2
  lens.position.set(0, 15.55, 21)
  head.add(lens)
  for (const [radius, x, y, color] of [
    [.95, 0, 0, 0x2d3e53], [.74, 0, 0, 0x0b1626], [.31, -.34, .3, 0xc3ddff], [.14, .39, -.36, 0x649edc],
  ]) {
    const disc = new THREE.Mesh(new THREE.CircleGeometry(radius, 24), new THREE.MeshBasicMaterial({ color }))
    disc.position.set(x, y, (1.5 - radius) * .17)
    lens.add(disc)
  }
}

// The GLB is a CAD assembly in millimetres. Its local +Y faces the user and
// -Z points up. Mount the three groups on the actual servo axes in that frame.
function mount(scene, model, lcd) {
  const head = model.getObjectByName('_00_stackchan450_1')
  const neck = model.getObjectByName('_00_stackchan450_2')
  const base = model.getObjectByName('_00_stackchan450_3')
  const assembly = new THREE.Group()
  const yaw = new THREE.Group()
  const pitch = new THREE.Group()
  assembly.rotation.x = Math.PI / 2
  for (const piece of [head, neck, base]) {
    piece.rotation.set(0, 0, 0)
    piece.position.set(0, 0, 0)
  }
  assembly.add(yaw, base)
  yaw.position.y = hingeDepth
  yaw.add(neck, pitch)
  pitch.add(head)
  neck.position.y = head.position.y = -hingeDepth
  scene.add(assembly)

  // Use satin plastic on the casing and slightly rougher metal on the feet.
  const finishes = {
    MTL0: [0xf2f3f5, .42, 0],
    MTL1: [0xfe6b32, .35, .02],
    MTL2: [0x434b54, .31, .46],
    MTL7: [0x141820, .29, .16],
    MTL8: [0x212933, .29, .4],
    MTL10: [0xdadfe2, .4, .25],
    MTL12: [0xdee4e8, .37, .1],
    MTL13: [0xfb712d, .33, .01],
    MTL1_001: [0xbfc4c9, .37, .08],
    MTL2_001: [0x434951, .44, .25],
    MTL0_002: [0xe4e7ec, .42, .12],
    MTL1_002: [0x363c43, .73, 0],
    MTL2_002: [0xaeb6be, .38, .24],
  }
  let strip, bezel
  assembly.traverse(mesh => {
    if (!mesh.isMesh) return
    const material = mesh.material
    const [color, roughness, metalness] = finishes[material.name] ?? [0xdfdfe1, .42, .07]
    material.color.setHex(color)
    material.roughness = roughness
    material.metalness = metalness
    mesh.castShadow = true
    mesh.receiveShadow = mesh.parent === base
    if (material.name === 'MTL12') strip = mesh
    if (material.name === 'MTL7') bezel = mesh
  })
  finishGlass(head, bezel)
  const accent = new THREE.Mesh(new THREE.CylinderGeometry(23.1, 23.1, .66, 96, 1, true),
    new THREE.MeshStandardMaterial({ color: 0xff7535, roughness: .48 }))
  accent.rotation.x = Math.PI / 2
  accent.position.z = 31.7
  yaw.add(accent)

  // Map the twelve independently driven lights along the two diffuser rails.
  const colors = new Uint8ClampedArray(12 * 4)
  const glow = new THREE.DataTexture(colors, 6, 2)
  glow.colorSpace = THREE.SRGBColorSpace
  glow.magFilter = glow.minFilter = THREE.LinearFilter
  glow.needsUpdate = true
  const { position, uv } = strip.geometry.attributes
  for (let i = 0; i < position.count; ++i) {
    uv.setXY(i, (-3.5 - position.getY(i)) / 31.2, position.getX(i) < 0 ? .25 : .75)
  }
  strip.material.emissiveMap = glow
  strip.material.emissive.setHex(0xffffff)
  strip.material.emissiveIntensity = 1.65
  const setLeds = (leds) => {
    const values = typeof leds === 'string' ? leds.split(',') : leds
    if (!values || values.length !== 12) return false
    let changed = false
    for (let i = 0; i < 12; ++i) {
      const rgb = typeof values[i] === 'number' ? values[i] : parseInt(values[i].replace(/^#/, ''), 16)
      const index = i * 4
      if (rgb === (colors[index] << 16 | colors[index + 1] << 8 | colors[index + 2])) continue
      colors.set([(rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255], index)
      changed = true
    }
    glow.needsUpdate = changed
    return changed
  }

  // The actual bezel aperture is 41.6 × 31.4 mm, at Y=15.55.
  const texture = new THREE.CanvasTexture(lcd)
  texture.colorSpace = THREE.SRGBColorSpace
  texture.minFilter = THREE.LinearFilter
  texture.generateMipmaps = false
  const screen = new THREE.Mesh(new THREE.PlaneGeometry(41.8, 31.5),
    new THREE.MeshBasicMaterial({ map: texture, toneMapped: false }))
  screen.position.y = 15.61
  screen.rotation.x = -Math.PI / 2
  head.add(screen)
  return { head, screen, yaw, pitch, texture, setLeds }
}

function lightStudio(scene) {
  const key = new THREE.DirectionalLight(0xfffaf3, 2.51)
  key.position.set(-46, 90, 110)
  key.castShadow = true
  key.shadow.mapSize.set(1024, 1024)
  Object.assign(key.shadow.camera, { left: -72, right: 72, top: 72, bottom: -72, near: 20, far: 300 })
  key.shadow.normalBias = .38
  key.shadow.bias = -.0008
  key.shadow.radius = 5
  const rim = new THREE.DirectionalLight(0xfafcff, 1.36)
  rim.position.set(40, 24, -90)
  scene.add(key, rim, new THREE.HemisphereLight(0xe8ecf1, 0xa39e9b, 1.35))

  // Two overlapping penumbras anchor the feet without a visible floor plane.
  const canvas = document.createElement('canvas')
  canvas.width = canvas.height = 512
  const ctx = canvas.getContext('2d')
  for (const [radius, offset, alpha] of [[47, 23, .36], [12, 3, .64]]) {
    ctx.filter = 'blur(' + radius + 'px)'
    ctx.fillStyle = 'rgba(27, 38, 53, ' + alpha + ')'
    ctx.beginPath()
    ctx.roundRect(149 + offset, 136 - offset, 214, 247, 37)
    ctx.fill()
  }
  const shadow = new THREE.Mesh(new THREE.PlaneGeometry(112, 112),
    new THREE.MeshBasicMaterial({ transparent: true, depthWrite: false, map: new THREE.CanvasTexture(canvas) }))
  shadow.rotation.x = -Math.PI / 2
  shadow.position.set(0, -43.5, -14)
  scene.add(shadow)
}

export async function createRobot(container, lcdCanvas, onTouch, onHead) {
  const gltf = await new GLTFLoader().loadAsync(new URL('../assets/robot.glb', import.meta.url).href)
  const scene = new THREE.Scene()
  const camera = new THREE.PerspectiveCamera(21, 1, 8, 1100)
  const { head, screen, texture, yaw, pitch, setLeds } = mount(scene, gltf.scene, lcdCanvas)
  lightStudio(scene)
  const renderer = new THREE.WebGLRenderer({ alpha: true, antialias: true })
  renderer.shadowMap.enabled = true
  renderer.shadowMap.type = THREE.PCFShadowMap
  renderer.shadowMap.autoUpdate = false
  renderer.shadowMap.needsUpdate = true
  const canvas = renderer.domElement
  Object.assign(canvas.style, { display: 'block', width: '100%', height: '100%', touchAction: 'none' })
  canvas.setAttribute('aria-label', 'StackChan')
  container.append(canvas)
  const view = { ...front }
  const target = new THREE.Vector3()
  let frame = 0
  let disposed = false
  // Idle firmware draws no frames. Coalesce the LCD, servo and orbit updates.
  function draw() {
    if (frame || disposed) return
    frame = requestAnimationFrame(() => {
      frame = 0
      renderer.render(scene, camera)
    })
  }
  function aim() {
    const overhead = Math.abs(Math.sin(pitch.rotation.x)) * 20 - pitch.position.z
    target.set(1.7, -11.9 + overhead * .45, -15.2)
    const span = Math.max(98 + overhead, 94 / camera.aspect)
    const distance = span / (2 * Math.tan(degToRad(camera.fov) / 2) * view.zoom)
    camera.position.setFromSphericalCoords(distance, Math.PI / 2 - view.elevation, view.azimuth).add(target)
    camera.lookAt(target)
    camera.updateMatrixWorld()
    draw()
  }
  function resize() {
    const w = container.clientWidth, h = container.clientHeight
    if (!w || !h) return
    renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2))
    renderer.setSize(w, h, false)
    camera.aspect = w / h
    camera.updateProjectionMatrix()
    aim()
  }
  function zoomBy(factor) {
    view.zoom = clamp(view.zoom * factor, .65, 2.8)
    aim()
  }
  const observer = new ResizeObserver(resize)
  observer.observe(container)
  resize()

  const ray = new THREE.Raycaster()
  const point = new THREE.Vector2()
  function hit(event) {
    const rect = canvas.getBoundingClientRect()
    point.set((event.clientX - rect.left) / rect.width * 2 - 1, 1 - (event.clientY - rect.top) / rect.height * 2)
    ray.setFromCamera(point, camera)
    const uv = ray.intersectObject(screen, false)[0]?.uv
    if (uv) return { x: clamp(Math.floor(uv.x * 320), 0, 319), y: clamp(Math.floor((1 - uv.y) * 240), 0, 239) }
    const surface = ray.intersectObject(head)[0]
    if (!surface) return null
    const local = head.worldToLocal(surface.point)
    if (local.z > -24) return null
    return { zone: local.y > -6 ? 'front' : local.y > -26 ? 'middle' : 'back' }
  }
  let active, last
  function send(key, down) {
    if (key.zone) onHead(key.zone, down)
    else onTouch(key.x, key.y, down)
  }
  function release() {
    if (last) send(last, false)
    active = last = null
    canvas.style.cursor = ''
  }
  canvas.oncontextmenu = event => event.preventDefault()
  canvas.onwheel = event => {
    event.preventDefault()
    zoomBy(Math.exp(clamp(-event.deltaY * .0014, -.4, .4)))
  }
  canvas.onpointerdown = event => {
    if (active || ![0, 2].includes(event.button)) return
    if (event.button === 0) {
      last = hit(event)
      if (!last) return
      send(last, true)
    } else canvas.style.cursor = 'grabbing'
    canvas.setPointerCapture(event.pointerId)
    active = { pointerId: event.pointerId, button: event.button, clientX: event.clientX, clientY: event.clientY }
  }
  canvas.onpointermove = event => {
    if (!active) {
      canvas.style.cursor = hit(event) ? 'pointer' : ''
    } else if (active.pointerId !== event.pointerId) return
    else if (active.button === 2) {
      view.azimuth -= (event.clientX - active.clientX) * .009
      view.elevation = clamp(view.elevation + (event.clientY - active.clientY) * .007, -.2, 1.48)
      active.clientX = event.clientX
      active.clientY = event.clientY
      aim()
    } else {
      const next = hit(event)
      if (!next || Boolean(last.zone) !== Boolean(next.zone)) return release()
      if (next.zone !== last.zone) send(last, false)
      if (!next.zone || next.zone !== last.zone) send(next, true)
      last = next
    }
  }
  canvas.onpointerup = canvas.onpointercancel = canvas.onlostpointercapture = event => {
    if (event.pointerId === active?.pointerId) release()
  }
  window.addEventListener('blur', release)

  return {
    setPose(yawDegrees, pitchDegrees, leds) {
      const a = degToRad(yawDegrees || 0)
      const b = degToRad(45 - clamp(pitchDegrees ?? 45, 0, 90))
      if (a !== yaw.rotation.z || b !== pitch.rotation.x) {
        yaw.rotation.z = a
        pitch.rotation.x = b
        // The GLB is a static assembly. Keep the low edge clear of the base
        // when tilting it around the head's centre instead of its real linkage.
        pitch.position.z = Math.min(0, 32 - 27 * Math.cos(b) - (b > 0 ? 33.4 : 28.2) * Math.abs(Math.sin(b)))
        renderer.shadowMap.needsUpdate = true
        aim()
      }
      if (setLeds(leds)) draw()
    },
    refresh() {
      texture.needsUpdate = true
      draw()
    },
    resetView() {
      Object.assign(view, front)
      aim()
    },
    zoomBy,
    dispose() {
      disposed = true
      release()
      observer.disconnect()
      window.removeEventListener('blur', release)
      cancelAnimationFrame(frame)
      scene.traverse(node => {
        if (node.isMesh) {
          node.geometry.dispose()
          node.material.map?.dispose()
          node.material.emissiveMap?.dispose()
          node.material.dispose()
        }
        node.shadow?.dispose()
      })
      renderer.dispose()
      canvas.remove()
    },
  }
}

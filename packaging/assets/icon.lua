-- GPUInfo icon in the manner of the Gorilla set: drawn from geometry only.
-- Params: outdir. Writes gpuinfo.png and gpuinfo-selected.png.
local outdir = app.params.outdir
local pc = app.pixelColor
local N, K = 64, 8
local sqrt, abs, max, min, floor = math.sqrt, math.abs, math.max, math.min, math.floor
local LINE = 1.7                              -- outer contour, px

-- Card space: u along the card, v across it, turned about (CX, CY).
local CX, CY, ANG = 34, 26, math.rad(-24)
local ca, sa = math.cos(ANG), math.sin(ANG)
local function toCard(x, y)
  local dx, dy = x - CX, y - CY
  return dx * ca + dy * sa, -dx * sa + dy * ca
end
local function box(u, v, u0, v0, u1, v1, r)   -- signed distance, rounded box
  local qx = abs(u - (u0 + u1) / 2) - (u1 - u0) / 2 + r
  local qy = abs(v - (v0 + v1) / 2) - (v1 - v0) / 2 + r
  local ax, ay = max(qx, 0), max(qy, 0)
  return sqrt(ax*ax + ay*ay) + min(max(qx, qy), 0) - r
end
local function mix(a, b, t)
  t = max(0, min(1, t))
  return { a[1]+(b[1]-a[1])*t, a[2]+(b[2]-a[2])*t, a[3]+(b[3]-a[3])*t }
end

local BLACK = {0, 0, 0}
local FU, FV, FR = 6, -0.4, 11.4               -- fan
local BX, BY, BR = 51.5, 51.5, 10.8           -- badge, radius with contour

local function face(u, v) return box(u, v, -21, -14.5, 22, 14, 4) end
local function side(x, y)                     -- the card's thickness, straight down
  local d = 99
  for t = 0, 4 do local u, v = toCard(x, y - t); d = min(d, face(u, v)) end
  return d
end
local function bracket(u, v)
  return min(box(u, v, -25.4, -16, -20.6, 20.5, 0.8), box(u, v, -28, -16, -21, -13, 0.8))
end
local function pcb(u, v) return box(u, v, -13, 10, 15, 22.5, 0.6) end

local function cardColour(x, y)
  local u, v = toCard(x, y)
  local b = bracket(u, v)
  if b <= 0 then
    for _, s in ipairs{ {-9.5, -3}, {0, 6.5} } do      -- output sockets
      if box(u, v, -24, s[1], -22, s[2], 0.6) <= 0 then return {40, 44, 52} end
    end
    return mix({250, 250, 250}, {150, 154, 162}, (v + 15) / 35)
  end
  if b <= 1.2 then return BLACK end
  local f = face(u, v)
  if f <= 0 then
    local dx, dy = u - FU, v - FV
    local r = sqrt(dx*dx + dy*dy)
    if r <= FR then
      if r > FR - 1.1 then return BLACK end
      if r <= 3.3 then
        if r > 2.5 then return BLACK end
        return mix({255, 255, 255}, {140, 146, 156}, (dy + dx + 3.5) / 7)
      end
      local s = (7 * (math.atan(dy, dx) / (2 * math.pi)) + r * 0.09) % 1
      if s < 0.74 then return mix({138, 147, 164}, {54, 60, 74}, s / 0.74) end
      return {10, 11, 15}
    end
    if r <= FR + 1.2 then return mix({120, 126, 136}, {255, 255, 255}, (dx + dy + 12) / 24) end
    for i = 0, 3 do                                          -- vents
      if box(u, v, -17, -7.6 + i*4, -8.6, -5.7 + i*4, 0.9) <= 0 then return {52, 58, 70} end
    end
    if f > -1.2 and v < 6 then return {255, 255, 255} end                  -- lit rim
    return mix({246, 247, 249}, {168, 174, 184}, ((u + 21) / 43 * 0.45 + (v + 13) / 26 * 0.75))
  end
  local s = side(x, y)
  if s <= 0 then
    if f <= 0.7 then return {30, 32, 38} end
    return mix({128, 134, 146}, {78, 84, 96}, (u + 21) / 43)
  end
  local p = pcb(u, v)
  if p <= 0 then
    if s <= 0.9 then return BLACK end
    if u > -6 and u < -4.4 and v > 18.6 then return BLACK end
    if v > 19 and v < 22 and u > -11.2 and u < 14.4 then
      if (u + 11.2) % 3 < 2 then return mix({255, 226, 120}, {214, 160, 40}, (v - 19) / 3) end
    end
    return mix({86, 190, 92}, {30, 122, 52}, (v - 16) / 6)
  end
  if min(b, s, p) <= LINE then return BLACK end
end

local function badgeColour(x, y)
  local dx, dy = x - BX, y - BY
  local d = sqrt(dx*dx + dy*dy)
  if d > BR then return nil end
  if d > BR - LINE then return BLACK end
  if dx*dx + (dy + 4.9)^2 <= 1.8^2
    or (abs(dx) <= 1.5 and dy >= -2 and dy <= 6)
    or (dx >= -3.5 and dx <= 0 and dy >= -2 and dy <= -0.5)
    or (abs(dx) <= 3.5 and dy >= 4.5 and dy <= 6) then return {255, 255, 255} end
  if d > BR - LINE - 0.9 then return {150, 204, 255} end
  return mix({98, 172, 252}, {24, 88, 200}, (dy + 9) / 18)
end

-- Render with K x K samples per pixel, premultiplied.
local art = {}
for y = 0, N - 1 do for x = 0, N - 1 do
  local r, g, b, a = 0, 0, 0, 0
  for j = 0, K - 1 do for i = 0, K - 1 do
    local sx, sy = x + (i + 0.5) / K, y + (j + 0.5) / K
    local c = badgeColour(sx, sy) or cardColour(sx, sy)
    if c then r = r + c[1]; g = g + c[2]; b = b + c[3]; a = a + 1 end
  end end
  local q = K * K
  art[y*N+x] = { r/q, g/q, b/q, a/q }
end end

local out, sel = Image(N, N, ColorMode.RGB), Image(N, N, ColorMode.RGB)
local function al(x, y) return (x >= 0 and y >= 0 and x < N and y < N) and art[y*N+x][4] or 0 end
for y = 0, N - 1 do for x = 0, N - 1 do
  local s, k = 0, {1, 2, 1}
  for j = -1, 1 do for i = -1, 1 do s = s + al(x-1+i, y-1+j) * k[i+2] * k[j+2] / 16 end end
  local c = art[y*N+x]
  local a = c[4] + 0.3 * s * (1 - c[4])
  if a > 0.01 then
    local function ch(v, f) return min(255, floor(v / a * f + 0.5)) end
    local A = floor(a * 255 + 0.5)
    out:drawPixel(x, y, pc.rgba(ch(c[1],1), ch(c[2],1), ch(c[3],1), A))
    sel:drawPixel(x, y, pc.rgba(ch(c[1],.7), ch(c[2],.7), ch(c[3],.7), A))
  end
end end
out:saveAs(outdir .. "/gpuinfo.png")
sel:saveAs(outdir .. "/gpuinfo-selected.png")

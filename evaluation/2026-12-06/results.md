# ผลทดลอง FluidBrushCG — 6 ธันวาคม 2026

การทดลองเพิ่มเติมเรื่อง [การสุ่มภาพซ้ำและการสูญเสียรายละเอียด](../2026-12-09/README.md)
เป็นการจำลองบน CPU แยกจากผล GPU ในเอกสารนี้

เอกสารนี้เป็นหลักฐานสำหรับ [rubric ข้อ 3–5](../../docs/rubric-3-5.md) ตัวเลข
ทั้งหมดเป็นผลจากเครื่องและ workload ด้านล่าง ไม่ใช่การรับประกันคะแนน
ข้อมูลดิบอยู่ในโฟลเดอร์เดียวกัน ส่วนคู่มือแอปอยู่ใน [manual.md](../../docs/manual.md)
มีร่างรายงาน [PDF 4 หน้า](technical-report.pdf) และ
[LaTeX source](technical-report.tex) คอมไพล์ด้วย Tectonic 0.17.0 หลังเติม
ข้อมูลผู้เขียนแล้ว แต่ในเนื้อหารายงานยังมีประโยคเก่าให้แทนข้อมูล
placeholder มี font warning และคำเตือนจัดหน้าล้นเล็กน้อย ผู้ส่งงานต้อง
ตรวจและแก้ต้นฉบับ สร้าง PDF ใหม่ และตรวจรูปแบบก่อนส่ง

## สรุปที่สำคัญ

- สำหรับ 1080p, radius 0.07, 8 ท่อน และ midpoint ค่ากลางของ median
  compute จาก 3 รอบคือ **0.422528 ms** เทียบ fragment **0.009216 ms**:
  compute เป็นช่วงที่ใช้เวลามากกว่าในสองช่วงที่วัด ไม่ได้พิสูจน์ว่าเป็น
  คอขวดของทั้งระบบหรือระบุคำสั่ง shader ที่แพงที่สุด
- ทดลองแก้ compute 4 วิธีแล้ว **ยังไม่พบการเพิ่มความเร็วที่น่าเชื่อถือ**
  จึงคืน shader เดิม ไม่ควรอ้างว่าทำ optimization สำเร็จ
- 4K, radius 0.22, 128 ท่อน: compute median ในแต่ละรอบ **20.362–20.813
  ms** สูงกว่า 16.67 ms ซึ่งเป็นงบเวลาทั้งเฟรมที่ 60 FPS กรณีนี้แสดง
  ข้อจำกัดของ workload หนัก ไม่ได้วัด input latency หรือ FPS จริงของกรณีนี้
- เปิด synchronization validation โดยตั้งค่า layer และยืนยันด้วย probe
  ที่จงใจสร้าง hazard; การทดสอบแอปและ GPU regression ที่ตามมาไม่มี
  validation error/warning ใน log สำหรับกรณีที่รันเท่านั้น
- **ยังขาด:** optimization ที่วัดก่อน–หลังแล้วดีขึ้นอย่างน่าเชื่อถือ,
  วิธีวัดความคมเฉพาะงาน, การตรวจ interaction
  และ resize ผ่านหน้าต่างจริง รวมถึงผู้ส่งงานต้องแก้ประโยค placeholder
  และตรวจรายงานก่อนส่ง

## เครื่องมือและเงื่อนไข

Windows, NVIDIA GeForce RTX 4060 Laptop GPU, NVIDIA driver 610.91,
Vulkan SDK 1.4.363.0, CMake/Ninja, build **Debug**, Khronos validation เปิด
ตลอดการวัดในตาราง อ้างอิงโค้ดฐาน commit `9f437ffd475f7b1ba57dd45c846a4e9cb05b8c3c`
ร่วมกับการเพิ่ม `--no-vsync` และ metadata ในงานนี้; shader สุดท้ายเหมือน
โค้ดฐาน CPU reference เป็น Python float64 ใช้ procedural source

โปรแกรมขอ `VK_PRESENT_MODE_IMMEDIATE_KHR` ด้วย `--no-vsync`, รายงาน
`present_mode=immediate` ใน CSV, หน้าต่างและ swapchain 1280×720 ขณะที่
**canvas** มีขนาดตามตาราง ระบบแสดงผลหรือ compositor ยังอาจส่งผลต่อ
presentation ไม่ควรตีความ FPS ว่าเป็น refresh จริงของจอ

แต่ละชุดในตารางมี 3 รอบ รันตามลำดับ ไม่ได้สลับ A/B; แต่ละรอบทิ้ง 30
warm-up แล้วบันทึก 200 เฟรม ยกเว้น stress ใช้ warm-up 10 และวัด 50 เฟรม
GPU timestamp ของ `compute_ms` ครอบ dispatch คำนวณ canvas ส่วน
`graphics_fragment_ms` ครอบช่วง fragment ของการวาด ไม่ใช่เวลาทั้งเฟรม
และไม่ควรนำมาบวกเป็น total frame time โดยไม่ตรวจวิธีวัดเพิ่มเติม

ตารางย่อแสดง **median ของ median ทั้ง 3 รอบ** และ IQR ต่อรอบทั้งสาม
IQR คือ Q3−Q1 ภายในแต่ละรอบ ไม่ใช่ช่วงความเชื่อมั่น ความต่างของรอบและ
IQR ที่สูงบางชุดบ่งชี้ความแปรปรวน ควรทดลองซ้ำ/สลับลำดับและควบคุมโหลด
เครื่องก่อนสรุปความเร็วที่ต่างกันเล็กน้อย

## Ablation: ความละเอียดและขนาดแปรง

ใช้ลายเริ่มต้น procedural, เส้น demo 8 ท่อน, integrator midpoint และ
radius 0.07 ในตารางแรก อัตราส่วน 16:9 และโดเมน/เส้นทางเดียวกัน

| Canvas | Compute: median ของ 3 median (ms) | IQR แต่ละรอบ (ms) | Fragment: median ของ 3 median (ms) | CSV |
|---|---:|---|---:|---|
| 1280×720 | 0.207808 | 0.028240, 0.005584, 0.022896 | 0.009216 | `res-720-1..3.csv` |
| 1920×1080 | 0.422528 | 0.004848, 0.003744, 0.003880 | 0.009216 | `before-1..3.csv` |
| 3840×2160 | 1.974080 | 0.037808, 0.336240, 0.328896 | 0.037888 | `res-4k-1..3.csv` |

เปลี่ยน radius โดยตรึง canvas 1920×1080 และเงื่อนไขอื่น:

| Radius | Compute: median ของ 3 median (ms) | IQR แต่ละรอบ (ms) | CSV |
|---:|---:|---|---|
| 0.07 | 0.422528 | 0.004848, 0.003744, 0.003880 | `before-1..3.csv` |
| 0.12 | 0.633600 | 0.031640, 0.221504, 0.158592 | `radius-012-1..3.csv` |
| 0.17 | 0.862688 | 0.173344, 0.154640, 0.166904 | `radius-017-1..3.csv` |

นี่คือการเปลี่ยน workload/พารามิเตอร์ ไม่ใช่การปิดองค์ประกอบวิธี หาก
ผู้สอนกำหนดนิยาม ablation ว่าต้องถอดส่วนประกอบภายใน ควรยืนยันและเพิ่ม
การทดลองตามนิยามนั้น ทั้งสองตารางยังไม่ได้วัดคุณภาพที่แต่ละความละเอียด

ที่ 4K/radius 0.07/8 ท่อน มีการอ่านค่า FPS จาก title สามครั้งหลังรอ
เริ่มโปรแกรม 3 วินาที: **473.8, 452.7, 482.1 FPS**
([fps-4k.log](fps-4k.log)) เป็นอัตราที่แอปส่ง present ในหน้าต่าง
1280×720 ไม่ใช่อัตรา refresh จริงหรือ latency และไม่ใช่ผลของ stress case

## Baseline และคุณภาพ

Euler ใช้ kernel, adaptive step scale และเส้นทางเดียวกับ midpoint แต่
ใช้ Euler ลำดับหนึ่งแทน midpoint ไม่ใช่ baseline ผสมสีโดยตรงจาก proposal
ที่ 1080p/radius 0.07/8 ท่อน Euler ได้ compute median ของ 3 median
**0.320240 ms** (IQR 0.021944, 0.018560, 0.017184 ms;
`euler-1..3.csv`) ซึ่งเร็วกว่า midpoint ในชุดนี้ แต่ไม่ใช่การ optimize
midpoint เพราะเป็นคนละวิธีและมีผลต่อคุณภาพ

คุณภาพวัดภาพ GPU 64×36, 8 ท่อน เทียบ CPU midpoint ที่ใช้ alpha 0.025
แทน alpha 0.1 ของแอป พิกเซล GPU เป็น RGB จาก canvas 8 บิตเชิงเส้น
PSNR คำนวณในช่วง [0,1] และ reference ใช้ kernel กับการจำกัดอิทธิพล
เดียวกัน พื้นที่ affected คือพิกเซลที่เส้นทางย้อนของ reference เข้าภายใน
10 radius จากท่อนเส้นอย่างน้อยหนึ่งท่อน

| GPU integrator | Radius | Affected pixels | PSNR ทั้งภาพ (dB) | PSNR affected (dB) | หลักฐาน |
|---|---:|---:|---:|---:|---|
| midpoint | 0.07 | 1318 | 58.721 | 58.668 | [JSON](quality-mid-007.json), [PPM](quality-mid-007.ppm) |
| Euler | 0.07 | 1318 | 43.830 | 41.464 | [JSON](quality-euler-007.json), [PPM](quality-euler-007.ppm) |
| midpoint | 0.12 | 2228 | 55.903 | 55.812 | [JSON](quality-mid-012.json), [PPM](quality-mid-012.ppm) |
| midpoint | 0.17 | 2304 | 58.526 | 58.526 | [JSON](quality-mid-017.json), [PPM](quality-mid-017.ppm) |

PSNR ไม่ใช่การวัดความคมโดยตรง และ reference ไม่ใช่ ground truth ทาง
ฟิสิกส์หรือภาพจากงานวิจัย ขอบเขต affected เปลี่ยนเมื่อ radius เปลี่ยน
จึงไม่ควรอ่านความต่างของ PSNR ระหว่าง radius ว่าเกิดจาก radius อย่างเดียว
เครื่องมือยังไม่รองรับการเปรียบเทียบภาพนำเข้า

![Midpoint, Euler และความต่างขยาย 8 เท่า](comparison.png)

ภาพจากซ้ายไปขวา: midpoint, Euler, absolute RGB difference ระหว่างสองภาพ
ขยาย **8 เท่าใน linear RGB** (ไม่ใช่ภาพเทียบ reference) แล้วแปลงเป็น sRGB
และขยาย nearest-neighbor 8 เท่าเพื่อดูพิกเซล วิธีสร้างอยู่ใน
[visualize.py](visualize.py), ใช้ Pillow; ภาพขยายไม่เพิ่มรายละเอียดจริง
กรณี Euler มี PSNR ต่ำกว่า midpoint เมื่อเทียบ reference และแสดงข้อแลกเปลี่ยน
ด้านคุณภาพ แต่ไม่ได้หมายความว่า midpoint เป็น ground truth

## กรณี workload หนัก

ที่ 4K, radius 0.22, midpoint, 128 ท่อน, warm-up 10 และวัด 50 เฟรม
compute median/IQR ของสามรอบเป็น 20.361552/0.465576,
20.779056/0.528048 และ 20.813312/0.513872 ms
([รอบ 1](stress-4k-1.csv), [รอบ 2](stress-4k-2.csv),
[รอบ 3](stress-4k-3.csv)) แม้เฉพาะ compute ก็เกินงบ 16.67 ms ของ
60 FPS จึงเป็น **failure case ของเป้าหมายเวลา** ในเงื่อนไขนี้ ไม่ได้
พิสูจน์ว่าโปรแกรมค้างหรือจอแสดงน้อยกว่า 60 FPS จริง

อีกชุดที่ 1080p/radius 0.07/128 ท่อนมี median ของ 3 median 2.716144 ms
(`long-128-1..3.csv`) แต่จำนวนท่อนมากขึ้นยังเปลี่ยนการแบ่งเส้นทาง demo
จึงไม่ใช่การเปรียบเทียบกับ 8 ท่อนที่เปลี่ยนเพียงจำนวนงานอย่างสมบูรณ์

## การทดลอง optimization ที่ไม่สำเร็จ

วัดก่อนและหลังโดยใช้ 1080p, radius 0.07, 8 ท่อน, validation on,
immediate, 30 warm-up และ 200 เฟรมต่อรอบเหมือนกัน สามรอบต่อรุ่นสำหรับสามวิธีแรก:

| รุ่นทดลอง | Compute median ของ 3 median (ms) | IQR แต่ละรอบ (ms) | ผล |
|---|---:|---|---|
| ก่อนแก้ | 0.422528 | 0.004848, 0.003744, 0.003880 | `before-1..3.csv` |
| เช็กระยะกำลังสองก่อน sqrt | 0.452560 | 0.147168, 0.145808, 0.167232 | `candidate-1..3.csv` |
| เปลี่ยน workgroup 8×8 เป็น 16×8 | 0.434864 | 0.188072, 0.176200, 0.173840 | `workgroup-1..3.csv` |
| จัดรูป kernel เพื่อลดการหารซ้ำ | 0.443712 | 0.033048, 0.175824, 0.174672 | `kernel-1..3.csv` |

การเปลี่ยน workgroup ปรับทั้ง shader และการคำนวณจำนวนกลุ่มใน host;
kernel แทน `(a-1)*dx+b*r*dot(r,dx)` ด้วยการรวมตัวเศษแล้วหาร
`regularizedRadiusCubed` ครั้งเดียว ทั้งสามรุ่น **ทดลองแยกจากกัน**
ไม่ได้นำมารวมกัน ผลภาพ 64×36/radius 0.07/8 ท่อนของทั้งสามตรงกับภาพ
ก่อนแก้ระดับไบต์ (SHA-256
`9433e8208b624bac05084e9bb0a448f92bccddd7f91a4a7cb23290706f1b4f8b`);
การตรงกันหนึ่งกรณีไม่พิสูจน์ว่าทุกอินพุตเท่ากัน

รุ่นทดลองมี IQR สูงและรันหลัง baseline ตามลำดับ จึงยังแยกผลของตัวแก้
จากความผันผวน/โหลดเครื่องไม่ได้ ไม่มีหลักฐานพอจะเลือกใช้หรืออ้าง speedup
ต่อมาได้ลอง **วิธีที่สี่** คือเช็กกรอบสี่เหลี่ยมรอบท่อนเส้นที่ขยายตาม
radius ก่อนคำนวณระยะจริง และวัดสลับ baseline/รุ่นทดลองสามคู่:

| Workload | ก่อน: median ทั้ง 3 รอบ (ms) | หลัง: median ทั้ง 3 รอบ (ms) | CSV |
|---|---|---|---|
| 1080p, radius 0.07, 8 ท่อน | 0.441200, 0.422816, 0.422512 | 0.417552, 0.432752, 0.417280 | `interleave-baseline/bounds-1..3.csv` |
| 1080p, radius 0.07, 128 ท่อน | 2.333008, 2.715200, 2.703072 | 2.802576, 2.794000, 2.392416 | `interleave128-baseline/bounds-1..3.csv` |

ผล 8 ท่อนต่างกันเล็กน้อยและไม่ชนะทุกคู่ ส่วน 128 ท่อนมีความแปรปรวน
มาก จึงยังสรุป speedup ไม่ได้ ภาพ 64×36 ของวิธีที่สี่ตรง baseline
ระดับไบต์เช่นกัน แต่ยังไม่พิสูจน์ทุกอินพุต Shader สุดท้ายจึงกลับเป็น
รุ่นก่อนแก้ งานข้อนี้ยังต้องหาและยืนยัน optimization พร้อมข้อมูลก่อน–หลัง
ที่น่าเชื่อถือ

## Pipeline และ synchronization

```text
เมาส์/ขนาดแปรง -> CPU: ประวัติท่อนเส้น
       -> mapped stroke buffer ตาม frame slot --(fence ก่อน CPU ใช้ซ้ำ)-->
compute descriptor: stroke buffer + source image + storage canvas
       -> compute dispatch เขียน canvas
       --(image barrier: compute storage write -> fragment sampled read)-->
graphics descriptor: sampled canvas -> fullscreen triangle -> swapchain image
       --(layout transition + render-finished semaphore)--> present
```

Canvas สองภาพสลับกัน; barrier ก่อนเขียนภาพซ้ำรอการใช้งาน compute/
fragment ที่เกี่ยวข้อง ภาพอยู่ใน layout `GENERAL`; acquire semaphore รอที่
color attachment output ก่อนใช้ swapchain image และ render-finished semaphore
ผูกกับ swapchain image ไม่ใช่ frame slot เพื่อไม่ใช้ซ้ำขณะ present ยังถืออยู่
ฟังก์ชัน resize รอ GPU ก่อนสร้าง resource ใหม่ การบันทึกภาพใช้ transfer
barrier และ readback ดูรายละเอียดใน [skeleton.md](../../docs/skeleton.md)

ตั้ง [vk_layer_settings.txt](vk_layer_settings.txt) ให้
`khronos_validation.validate_sync = true` แล้วรัน
[probe](../../tests/test_gpu_brush.cpp) ที่จงใจบันทึก `vkCmdFillBuffer`
เขียน buffer เดิมสองครั้งโดยไม่มี barrier **โดยไม่ submit คำสั่งนั้น**
[sync-probe.log](sync-probe.log) แสดง `WRITE_AFTER_WRITE hazard detected`
ตามที่คาด; [control](sync-probe-control.log) ไม่ตั้งค่านี้และไม่พบข้อความ
จึงเป็นการยืนยันการตั้งค่าในเครื่อง/SDK นี้ ข้อความ error ใน probe เป็น
ผลที่ตั้งใจ ไม่ใช่ error ของแอปปกติ

GPU regression ตรวจ stroke, radius, image import, reset และ renderer resize:
[sync-validation-clean.log](sync-validation-clean.log) ผ่านและไม่มีข้อความ
`[vulkan error]`/`[vulkan warning]`; แอปจริงรัน 60 เฟรมพร้อม demo และ
capture ใน [sync-app.log](sync-app.log) โดยไม่พบข้อความดังกล่าว
การทดสอบ renderer resize ไม่เท่ากับการลากหน้าต่างจริง

เก็บ [RenderDoc frame capture](renderdoc-frame_frame3.rdc) ด้วย RenderDoc
1.47 และตรวจว่า replay หนึ่งรอบสำเร็จ พร้อม
[thumbnail](renderdoc-thumbnail.png) ที่ดึงจาก capture ไฟล์ XML ที่ export
ออกมาตรวจพบ `vkCmdDispatch`, `vkCmdPipelineBarrier2`, `vkCmdDraw` และ
`vkQueuePresentKHR` โดยไม่ได้อ้างว่าเป็นการตรวจสอบ synchronization ทุกกรณี

เนื่องจากสั่ง capture ด้วยคีย์ผ่าน foreground window ไม่ได้ จึง build สำเนา
source แยกใน session โดยเพิ่มเฉพาะการเรียก `RENDERDOC_GetAPI` และ
`TriggerCapture` หลังเฟรมที่ 2 ไม่เปลี่ยน pipeline/shader จากรุ่นที่ใช้
ทดลอง Capture นี้เป็นเฟรมที่ 3, canvas 256×144, demo 8 ท่อน, FIFO และ
validation เปิด ไม่ใช่ profile run หรือการวาดเมาส์จริง เปิดไฟล์ `.rdc`
ใน RenderDoc เพื่อดู event/resource ได้ สำหรับการสร้างซ้ำตามปกติให้เปิด
แอปผ่าน RenderDoc แล้วกด F12 ในหน้าต่างเป้าหมาย

[renderdoc-api-capture.log](renderdoc-api-capture.log) มี loader warning
เนื่องจากใช้ `VK_LAYER_PATH` และ `VK_INSTANCE_LAYERS` เพื่อโหลด portable
layer โดยไม่แก้ registry ของเครื่อง; จึงแยกจาก log validation ปกติ
ข้างต้น ไม่ใช้ capture นี้เป็นหลักฐานว่าไม่มี warning

## คำสั่งทำซ้ำ

สร้างโปรแกรมตาม [README](../../README.md) แล้วเปลี่ยน path executable
ให้ตรงกับ build ของเครื่อง ตัวอย่างชุด 1080p และประเมินภาพ:

```powershell
.\out\build\FluidBrushCG.exe --no-vsync --validation --frames 230 `
  --resolution 1920x1080 --demo-segments 8 --brush-radius 0.07 `
  --integrator midpoint --warmup 30 --profile run.csv
.\out\build\FluidBrushCG.exe --no-vsync --validation --frames 2 `
  --resolution 64x36 --demo-segments 8 --brush-radius 0.07 `
  --integrator midpoint --capture test.ppm
python tools\quality_evaluation.py --width 64 --height 36 --segments 8 `
  --brush-radius 0.07 --gpu-capture test.ppm
```

ทำซ้ำ 3 รอบต่อชุดโดยใช้ชื่อ CSV ต่างกัน; เปลี่ยน resolution/radius/
integrator ตามตารางทีละตัวแปร สำหรับ stress ใช้ `--frames 60 --warmup 10
--resolution 3840x2160 --brush-radius 0.22 --demo-segments 128`
อย่าใช้ไฟล์ capture ที่มีอยู่เป็น output หากต้องการเก็บของเดิม

```powershell
$env:VK_LAYER_SETTINGS_PATH = (Resolve-Path .\evaluation\2026-12-06).Path
.\out\build\FluidBrushGpuTest.exe --sync-probe
ctest --test-dir out\build --output-on-failure -V -R gpu_brush_radius
Remove-Item Env:VK_LAYER_SETTINGS_PATH
```

Probe ต้องแสดง **error ที่ตั้งใจสร้าง** `WRITE_AFTER_WRITE hazard detected`;
GPU regression ปกติต้องไม่มี validation error/warning โปรดตรวจ log ด้วย
เพราะ validation callback ไม่ได้ทำให้ process ออกด้วย error code โดยอัตโนมัติ

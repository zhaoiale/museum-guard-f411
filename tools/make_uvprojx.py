import io, re, os, sys

TPL = r"C:\Users\zjl\STM32Cube\Repository\STM32Cube_FW_F4_V1.28.3\Projects\STM32F411E-Discovery\Templates\MDK-ARM\Project.uvprojx"
OUT = r"C:\Users\zjl\Doubao\chats\2026-11-10\new-chat\MuseumGuard-F411\MDK-ARM\MuseumGuard.uvprojx"

with io.open(TPL, "r", encoding="utf-8", errors="replace") as f:
    txt = f.read()

# --- device / pack / cpu ---
txt = txt.replace("STM32F411VETx", "STM32F411CEUx")
txt = txt.replace("Keil.STM32F4xx_DFP.2.15.0", "Keil.STM32F4xx_DFP.2.17.1")
txt = txt.replace("STM32F411xx.svd", "STM32F411.svd")

# --- target name ---
txt = re.sub(r"<TargetName>.*?</TargetName>", "<TargetName>MuseumGuard</TargetName>", txt, count=1)

# --- output ---
txt = re.sub(r"<OutputDirectory>.*?</OutputDirectory>", lambda m: "<OutputDirectory>.\\Objects\\</OutputDirectory>", txt, count=1)
txt = re.sub(r"<OutputName>.*?</OutputName>", "<OutputName>MuseumGuard</OutputName>", txt, count=1)
txt = re.sub(r"<CreateHexFile>.*?</CreateHexFile>", "<CreateHexFile>1</CreateHexFile>", txt, count=1)
txt = re.sub(r"<ListingPath>.*?</ListingPath>", r"<ListingPath>.\\Listings\\</ListingPath>", txt, count=1)

# --- defines & includes (first occurrence = C compiler) ---
defs = "USE_HAL_DRIVER,STM32F411xE"
incs = ("..\\Core\\Inc;..\\Modules\\Inc;"
        "..\\Drivers\\STM32F4xx_HAL_Driver\\Inc;"
        "..\\Drivers\\CMSIS\\Device\\ST\\STM32F4xx\\Include;"
        "..\\Drivers\\CMSIS\\Include;"
        "..\\Middlewares\\Third_Party\\FreeRTOS\\Source\\include;"
        "..\\Middlewares\\Third_Party\\FreeRTOS\\Source\\CMSIS_RTOS_V2;"
        "..\\Middlewares\\Third_Party\\FreeRTOS\\Source\\portable\\GCC\\ARM_CM4F")
txt = txt.replace("<Define>USE_HAL_DRIVER,STM32F411xE,USE_STM32F411E_DISCO</Define>",
                  "<Define>%s</Define>" % defs, 1)
txt = re.sub(r"<IncludePath>\.\.\\Inc;.*?</IncludePath>",
             lambda m: "<IncludePath>" + incs + "</IncludePath>", txt, count=1)

# --- path prefix: template sits 4 levels deep ---
txt = txt.replace("..\\..\\..\\..\\", "..\\")

HAL = ["stm32f4xx_hal.c","stm32f4xx_hal_cortex.c","stm32f4xx_hal_rcc.c","stm32f4xx_hal_rcc_ex.c",
       "stm32f4xx_hal_gpio.c","stm32f4xx_hal_dma.c","stm32f4xx_hal_dma_ex.c","stm32f4xx_hal_i2c.c",
       "stm32f4xx_hal_i2c_ex.c","stm32f4xx_hal_uart.c","stm32f4xx_hal_usart.c","stm32f4xx_hal_tim.c",
       "stm32f4xx_hal_tim_ex.c","stm32f4xx_hal_flash.c","stm32f4xx_hal_flash_ex.c","stm32f4xx_hal_pwr.c",
       "stm32f4xx_hal_pwr_ex.c","stm32f4xx_hal_rtc.c","stm32f4xx_hal_rtc_ex.c","stm32f4xx_hal_exti.c"]
MOD = ["bsp_sensors.c","bsp_hmi.c","bsp_net.c","app_monitor.c","app_alarm.c","app_net.c"]
RTOS = ["tasks.c","queue.c","list.c","timers.c","event_groups.c","stream_buffer.c","heap_4.c","port.c"]

def f(path, ftype, name):
    return ("        <File>\n"
            "          <FileName>%s</FileName>\n"
            "          <FileType>%d</FileType>\n"
            "          <FilePath>%s</FilePath>\n"
            "        </File>\n" % (name, ftype, path))

def group(gname, files):
    return ("      <Group>\n"
            "        <GroupName>%s</GroupName>\n"
            "        <Files>\n%s        </Files>\n"
            "      </Group>\n" % (gname, "".join(files)))

core = [("..\\Core\\Src\\main.c",1,"main.c"),
        ("..\\Core\\Src\\stm32f4xx_it.c",1,"stm32f4xx_it.c"),
        ("..\\Core\\Src\\stm32f4xx_hal_msp.c",1,"stm32f4xx_hal_msp.c"),
        ("..\\Core\\Src\\system_stm32f4xx.c",1,"system_stm32f4xx.c")]
startup = [("..\\MDK-ARM\\startup_stm32f411xe.s",2,"startup_stm32f411xe.s")]
modules = [("..\\Modules\\Src\\" + m,1,m) for m in MOD]
hal = [("..\\Drivers\\STM32F4xx_HAL_Driver\\Src\\" + h,1,h) for h in HAL]
rtos = []
for r in RTOS:
    if r in ("heap_4.c",):
        rtos.append(("..\\Middlewares\\Third_Party\\FreeRTOS\\Source\\portable\\MemMang\\" + r,1,r))
    elif r == "port.c":
        rtos.append(("..\\Middlewares\\Third_Party\\FreeRTOS\\Source\\portable\\GCC\\ARM_CM4F\\" + r,1,r))
    elif r == "cmsis_os2.c":
        rtos.append(("..\\Middlewares\\Third_Party\\FreeRTOS\\Source\\CMSIS_RTOS_V2\\" + r,1,r))
    else:
        rtos.append(("..\\Middlewares\\Third_Party\\FreeRTOS\\Source\\" + r,1,r))

new_groups = ("  <Groups>\n"
              + "".join([group("Core", [f(*x) for x in core]),
                         group("Startup", [f(*x) for x in startup]),
                         group("Modules", [f(*x) for x in modules]),
                         group("Drivers/STM32F4xx_HAL_Driver", [f(*x) for x in hal]),
                         group("Middlewares/FreeRTOS", [f(*x) for x in rtos])])
              + "  </Groups>")

txt = re.sub(r"<Groups>.*?</Groups>", lambda m: new_groups, txt, flags=re.S, count=1)

# remove leftover references to BSP include path (safety)
txt = txt.replace("USE_STM32F411E_DISCO", "")

with io.open(OUT, "w", encoding="utf-8", newline="\n") as f:
    f.write(txt)

print("written", OUT, os.path.getsize(OUT))

# validate XML
import xml.etree.ElementTree as ET
ET.parse(OUT)
print("XML OK")
print("device:", re.search(r"<Device>.*?</Device>", txt).group(0))
print("pack:", re.search(r"<PackID>.*?</PackID>", txt).group(0))
print("svd:", re.search(r"<SFDFile>.*?</SFDFile>", txt).group(0))

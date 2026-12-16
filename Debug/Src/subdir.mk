################################################################################
# Automatically-generated file. Do not edit!
# Toolchain: GNU Tools for STM32 (14.3.rel1)
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../Src/font8x16.c \
../Src/fsmc.c \
../Src/gpio.c \
../Src/ili9341.c \
../Src/lcd_font.c \
../Src/main.c \
../Src/motor_control.c \
../Src/spi.c \
../Src/stm32f4xx_hal_msp.c \
../Src/stm32f4xx_it.c \
../Src/syscalls.c \
../Src/sysmem.c \
../Src/system_stm32f4xx.c \
../Src/tim.c \
../Src/touch_ui.c \
../Src/xpt2046.c 

OBJS += \
./Src/font8x16.o \
./Src/fsmc.o \
./Src/gpio.o \
./Src/ili9341.o \
./Src/lcd_font.o \
./Src/main.o \
./Src/motor_control.o \
./Src/spi.o \
./Src/stm32f4xx_hal_msp.o \
./Src/stm32f4xx_it.o \
./Src/syscalls.o \
./Src/sysmem.o \
./Src/system_stm32f4xx.o \
./Src/tim.o \
./Src/touch_ui.o \
./Src/xpt2046.o 

C_DEPS += \
./Src/font8x16.d \
./Src/fsmc.d \
./Src/gpio.d \
./Src/ili9341.d \
./Src/lcd_font.d \
./Src/main.d \
./Src/motor_control.d \
./Src/spi.d \
./Src/stm32f4xx_hal_msp.d \
./Src/stm32f4xx_it.d \
./Src/syscalls.d \
./Src/sysmem.d \
./Src/system_stm32f4xx.d \
./Src/tim.d \
./Src/touch_ui.d \
./Src/xpt2046.d 


# Each subdirectory must supply rules for building sources it contributes
Src/%.o Src/%.su Src/%.cyclo: ../Src/%.c Src/subdir.mk
	arm-none-eabi-gcc "$<" -mcpu=cortex-m4 -std=gnu11 -g3 -DDEBUG -DUSE_HAL_DRIVER -DSTM32F407xx -c -I../Inc -I../Drivers/STM32F4xx_HAL_Driver/Inc -I../Drivers/STM32F4xx_HAL_Driver/Inc/Legacy -I../Drivers/CMSIS/Device/ST/STM32F4xx/Include -I../Drivers/CMSIS/Include -O0 -ffunction-sections -fdata-sections -Wall -fstack-usage -fcyclomatic-complexity -ftls-model=local-exec -MMD -MP -MF"$(@:%.o=%.d)" -MT"$@" --specs=nano.specs -mfpu=fpv4-sp-d16 -mfloat-abi=hard -mthumb -o "$@"

clean: clean-Src

clean-Src:
	-$(RM) ./Src/font8x16.cyclo ./Src/font8x16.d ./Src/font8x16.o ./Src/font8x16.su ./Src/fsmc.cyclo ./Src/fsmc.d ./Src/fsmc.o ./Src/fsmc.su ./Src/gpio.cyclo ./Src/gpio.d ./Src/gpio.o ./Src/gpio.su ./Src/ili9341.cyclo ./Src/ili9341.d ./Src/ili9341.o ./Src/ili9341.su ./Src/lcd_font.cyclo ./Src/lcd_font.d ./Src/lcd_font.o ./Src/lcd_font.su ./Src/main.cyclo ./Src/main.d ./Src/main.o ./Src/main.su ./Src/motor_control.cyclo ./Src/motor_control.d ./Src/motor_control.o ./Src/motor_control.su ./Src/spi.cyclo ./Src/spi.d ./Src/spi.o ./Src/spi.su ./Src/stm32f4xx_hal_msp.cyclo ./Src/stm32f4xx_hal_msp.d ./Src/stm32f4xx_hal_msp.o ./Src/stm32f4xx_hal_msp.su ./Src/stm32f4xx_it.cyclo ./Src/stm32f4xx_it.d ./Src/stm32f4xx_it.o ./Src/stm32f4xx_it.su ./Src/syscalls.cyclo ./Src/syscalls.d ./Src/syscalls.o ./Src/syscalls.su ./Src/sysmem.cyclo ./Src/sysmem.d ./Src/sysmem.o ./Src/sysmem.su ./Src/system_stm32f4xx.cyclo ./Src/system_stm32f4xx.d ./Src/system_stm32f4xx.o ./Src/system_stm32f4xx.su ./Src/tim.cyclo ./Src/tim.d ./Src/tim.o ./Src/tim.su ./Src/touch_ui.cyclo ./Src/touch_ui.d ./Src/touch_ui.o ./Src/touch_ui.su ./Src/xpt2046.cyclo ./Src/xpt2046.d ./Src/xpt2046.o ./Src/xpt2046.su

.PHONY: clean-Src


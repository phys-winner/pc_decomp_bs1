function PortText(English, Russian)
{
   return _root.PortRussian ? Russian : English;
}
function PortSectionKeys(Page)
{
   if(Page == 1) return ["fpsLimit","hdr","uiScale","playerFov","renderScale","upscaler","anisotropy","weaponFov"];
   if(Page == 3) return ["graphicsSettings","controlSettings","inputSettings","gameSettings"];
   if(Page == 5) return ["physicsRate","cutsceneFps","fixScrounger","mouseRaw","cheats","ammoSwitchButton","reloadAmmoLongPress","weaponSwitch"];
   if(Page == 6) return ["touchStickDeadZone","touchStickVisibility","touchStaticStick","padLookAcceleration",
      "touchSwipeSwitch","touchContextUse","touchDiary"];
   if(Page == 4) return ["touchScheme","touchWeaponBar","touchPrompts","touchUse","iosUiScale","haptic","hapticStrength","touchAimAssist","reloadDoubleTap","reloadRadial","touchVitals","padAimAssist"];
   return ["touchSensitivity","touchAcceleration","touchInvertY","touchGyro","touchGyroSensitivity","touchFireLook",
      "touchScale","touchOpacity","touchLeftHanded","touchMore","editLayout","resetLayout"];
}
function PortSectionSplit(Page)
{
   // Rows before the split fill the left column; the rest the right one.
   // Page 4 has twelve rows: six per column end above the status line.
   if(Page == 2) return 6;
   if(Page == 1) return 4;
   if(Page == 4) return 6;
   if(Page == 5) return 4;
   if(Page == 6) return 4;
   return 0;
}
function PortChoices(Key)
{
   if(Key == "ammoSwitchButton" || Key == "reloadAmmoLongPress" || Key == "weaponSwitch") return ["0","1"];
   if(Key == "touchStickVisibility") return ["0","1","2"];
   if(Key == "padLookAcceleration" || Key == "touchSwipeSwitch" || Key == "touchContextUse" || Key == "touchDiary") return ["0","1"];
   if(Key == "touchStaticStick" || Key == "touchWeaponBar" || Key == "reloadDoubleTap" || Key == "reloadRadial") return ["0","1"];
   if(Key == "renderer") return ["vulkan","vulkan-turnip","vulkan-panvk","gles"];
   if(Key == "fpsLimit") return _root.PortFpsChoices;
   if(Key == "mobileShaders" || Key == "hdr" || Key == "touchAcceleration" || Key == "touchFireLook" || Key == "touchInvertY" || Key == "touchLeftHanded" || Key == "touchMore" || Key == "touchVitals" || Key == "touchEnabled" || Key == "touchUse" || Key == "touchPrompts" || Key == "cutsceneFps" || Key == "fixScrounger" || Key == "mouseRaw" || Key == "haptic" || Key == "touchAimAssist" || Key == "padAimAssist") return ["0","1"];
   if(Key == "touchScheme") return ["0","1","2","3"];
   if(Key == "touchGyro") return ["0","1","2","3","4"];
   if(Key == "renderScale") return _root.PortRenderScales ? _root.PortRenderScales : ["50","60","70","80","90","100"];
   if(Key == "physicsRate") return ["30","60"];
   if(Key == "cheats") return ["0","1"];
   if(Key == "anisotropy") return ["0","4","8","16"];
   if(Key == "upscaler") return ["0","1"];
   return [];
}
function PortCaption(Key)
{
   var Value = _root.PortSliderValue(Key);
   if(Key == "ammoSwitchButton") return _root.PortText("Ammo switch button: ","Кнопка смены патронов: ") + _root.PortBoolean(Value);
   if(Key == "reloadAmmoLongPress") return _root.PortText("Ammo hold: switch+reload: ","Удержание патронов: смена+перезарядка: ") + _root.PortBoolean(Value);
   if(Key == "weaponSwitch") return _root.PortText("Weapon switching: ","Смена оружия: ") + (Value == "1" ? _root.PortText("Weapon list","Список оружия") : _root.PortText("Current","Текущая"));
   if(Key == "touchStickDeadZone")
      return _root.PortText("Dead zone: ","Мёртвая зона: ") + (isNaN(Number(Value)) ? 12 : Math.round(Number(Value))) + "%";
   if(Key == "touchStickVisibility")
      return _root.PortText("Stick display: ","Отображение стика: ") + (Number(Value) == 0 ?
         _root.PortText("Hidden","Скрыт") : (Number(Value) == 2 ? _root.PortText("Always","Всегда") :
            _root.PortText("While touching","При касании")));
   if(Key == "touchStaticStick") return _root.PortText("Fixed stick: ","Фиксированный стик: ") + _root.PortBoolean(Value);
   if(Key == "padLookAcceleration") return _root.PortText("Right stick acceleration: ","Ускорение правого стика: ") + _root.PortBoolean(Value);
   if(Key == "touchSwipeSwitch") return _root.PortText("Reload swipes: ","Свайпы по перезарядке: ") + _root.PortBoolean(Value);
   if(Key == "touchContextUse") return _root.PortText("Contextual Use: ","Действие по ситуации: ") + _root.PortBoolean(Value);
   if(Key == "touchDiary") return _root.PortText("Audio diary button: ","Кнопка аудиодневника: ") + _root.PortBoolean(Value);
   if(Key == "touchWeaponBar") return _root.PortText("Weapon selection: ","Выбор оружия: ") + _root.PortBoolean(Value);
   if(Key == "reloadDoubleTap") return _root.PortText("Double-tap reload: switch: ","Двойное касание: смена: ") + _root.PortBoolean(Value);
   if(Key == "reloadRadial") return _root.PortText("Hold reload: radial: ","Удержание: колесо: ") + _root.PortBoolean(Value);
   if(Key == "hapticStrength") return _root.PortText("Vibration strength: ","Сила вибрации: ") + _root.PortPercent(Value);
   // This player's AS1 equality also holds for "0" == undefined: a "0" value reads as "..." here.
   if(Value == undefined && !_root.PortSliderSpec(Key) && !_root.PortIndexedSlider(Key)) Value = "...";
   if(Key == "renderer") return _root.PortText("Renderer: ","Рендер: ") + (Value == "gles" ? "OpenGL ES" : (Value == "vulkan" ? "Vulkan" : (Value == "vulkan-turnip" ? "Vulkan (Turnip)" : (Value == "vulkan-panvk" ? "Vulkan (PanVK)" : Value))));
   if(Key == "fpsLimit") return _root.PortText("FPS limit: ","Ограничение FPS: ") + (Number(Value) == 0 ? _root.PortText("Display refresh rate","Частота дисплея") : Math.round(Number(Value) * 2) / 2);
   if(Key == "renderScale") return _root.PortText("Render size: ","Размер рендера: ") +
      (_root.PortRenderLabels && _root.PortRenderLabels[Value] ? _root.PortRenderLabels[Value] : Value + "%");
   if(Key == "playerFov") return _root.PortText("Player FOV: ","Обзор игрока: ") + Value + _root.PortText(" deg"," град.");
   if(Key == "weaponFov") return _root.PortText("Weapon FOV: ","Обзор оружия: ") + Value + _root.PortText(" deg"," град.");
   if(Key == "upscaler") return _root.PortText("Upscaling: ","Масштабирование: ") +
      (Value == "1" || Value == "2" ? "FSR 1" : _root.PortText("Off","Выкл."));
   if(Key == "touchEnabled") return _root.PortText("On-screen controls: ","Наэкранное управление: ") + _root.PortBoolean(Value);
   if(Key == "touchUse") return _root.PortText("Use button: ","Кнопка Использовать: ") + _root.PortBoolean(Value);
   if(Key == "touchPrompts") return _root.PortText("Touch prompts: ","Сенсорные подсказки: ") + _root.PortBoolean(Value);
   if(Key == "mobileShaders") return _root.PortText("Mobile shaders: ","Мобильные шейдеры: ") + _root.PortBoolean(Value);
   if(Key == "hdr") return _root.PortText("HDR rendering: ","HDR-рендеринг: ") + _root.PortBoolean(Value);
   if(Key == "uiScale") return _root.PortText("Interface scale: ","Масштаб интерфейса: ") + _root.PortPercent(Value);
   if(Key == "touchSensitivity") return _root.PortText("Sensitivity: ","Чувствительность: ") + Value;
   if(Key == "touchAcceleration") return _root.PortText("Look acceleration: ","Ускорение обзора: ") + _root.PortBoolean(Value);
   if(Key == "touchFireLook") return _root.PortText("Look with Fire: ","Обзор кнопкой огня: ") + _root.PortBoolean(Value);
   if(Key == "controlSettings") return _root.PortText("Touch controls...","Сенсорное управление...");
   if(Key == "graphicsSettings") return _root.PortText("Graphics settings...","Настройки графики...");
   if(Key == "inputSettings") return _root.PortText("Input and prompts...","Ввод и подсказки...");
   if(Key == "gameSettings") return _root.PortText("Game and fixes...","Игра и исправления...");
   if(Key == "anisotropy") return _root.PortText("Anisotropy: ","Анизотропия: ") + (Number(Value) > 1 ? Math.round(Number(Value)) + "x" : _root.PortText("Game","Игра"));
   if(Key == "physicsRate") return _root.PortText("Physics: ","Физика: ") + (Value == "..." ? Value : Math.round(Number(Value)) + _root.PortText(" Hz"," Гц") + (Number(Value) == 30 ? _root.PortText(" (original)"," (оригинал)") : ""));
   if(Key == "cutsceneFps") return _root.PortText("Cutscenes at 60 FPS: ","Ролики до 60 FPS: ") + _root.PortBoolean(Value);
   if(Key == "fixScrounger") return _root.PortText("Keep container items: ","Защита предметов: ") + _root.PortBoolean(Value);
   if(Key == "mouseRaw") return _root.PortText("Raw mouse: ","Мышь без сглаживания: ") + _root.PortBoolean(Value);
   if(Key == "cheats") return _root.PortText("Cheat menu: ","Меню читов: ") + _root.PortBoolean(Value);
   if(Key == "touchInvertY") return _root.PortText("Invert Y: ","Инверсия по Y: ") + _root.PortBoolean(Value);
   if(Key == "touchGyro") return _root.PortText("Gyroscope: ","Гироскоп: ") + (Number(Value) == 1 ? _root.PortText("While firing","При огне") : (Number(Value) == 2 ? _root.PortText("Always","Всегда") : (Number(Value) == 3 ? _root.PortText("While aiming","При прицеле") : (Number(Value) == 4 ? _root.PortText("Fire or aim","Огонь/прицел") : _root.PortText("Off","Выкл.")))));
   if(Key == "touchGyroSensitivity") return _root.PortText("Gyro sensitivity: ","Гироскоп, чувств.: ") + Value;
   if(Key == "touchScale") return _root.PortText("Size: ","Размер: ") + _root.PortPercent(Value);
   if(Key == "touchOpacity") return _root.PortText("Opacity: ","Непрозрачность: ") + _root.PortPercent(Value);
   if(Key == "touchLeftHanded") return _root.PortText("Left-handed: ","Для левши: ") + _root.PortBoolean(Value);
   if(Key == "touchMore") return _root.PortText("More button: ","Кнопка Еще: ") + _root.PortBoolean(Value);
   if(Key == "touchScheme")
   {
      var Raw = _root.PortValues[Key];
      var Name = Raw == "1" ? _root.PortText("Port","Порт") : (Raw == "2" ? "iPhone" : (Raw == "3" ? "iPad" : (Raw == "0" ? _root.PortText("Off","Выкл.") : (Raw == undefined ? "..." : Raw))));
      return _root.PortText("On-screen controls: ","Наэкранное управление: ") + Name;
   }
   if(Key == "iosUiScale") return _root.PortText("iOS interface scale: ","Масштаб интерфейса iOS: ") + _root.PortPercent(Value);
   if(Key == "haptic") return _root.PortText("Vibration: ","Вибрация: ") + _root.PortBoolean(Value);
   if(Key == "padAimAssist") return _root.PortText("Gamepad aim assist: ","Помощь прицела (геймпад): ") + _root.PortBoolean(Value);
   if(Key == "touchAimAssist") return _root.PortText("Touch aim assist: ","Помощь в прицеливании: ") + _root.PortBoolean(Value);
   if(Key == "touchVitals" || Key == "touchEnabled" || Key == "touchUse" || Key == "touchPrompts") return _root.PortText("Health gauge: ","Шкала здоровья: ") + _root.PortBoolean(Value);
   if(Key == "editLayout") return _root.PortText("Configure buttons...","Настроить кнопки...");
   return _root.PortText("Reset positions","Сбросить расстановку");
}
function PortPercent(Value)
{
   return Value == "..." ? Value : Math.round(Number(Value) * 100) + "%";
}
function PortBoolean(Value)
{
   return Value == "1" ? _root.PortText("On","Вкл.") : _root.PortText("Off","Выкл.");
}
function PortSet(Key, Value)
{
   _root.PortValues[Key] = Value;
   if(Key == "fpsChoices")
   {
      // The embedded player lacks String.split. Only parse an acknowledged value.
      var Choices = [];
      var Begin = 0;
      while(Begin < Value.length)
      {
         var End = Value.indexOf(",",Begin);
         if(End < Begin) End = Value.length;
         Choices[Choices.length] = Value.substring(Begin,End);
         Begin = End + 1;
      }
      _root.PortFpsChoices = Choices.length > 0 ? Choices : ["0"];
   }
   _root.PortRender();
}
function PortEntryCaption()
{
   return _root.PortSectionPage == 2 ? _root.PortText("Touch controls...","Сенсорное управление...") : _root.PortText("Additional...","Дополнительно...");
}
function PortEnterFromFooter()
{
   if(_root.PortPage) return;
   _root.PortOpenSection(_root.PortSectionPage);
}
function PortLayout()
{
   var Keys = _root.PortKeys;
   var Split = _root.PortSectionSplit(_root.PortPage);
   var Mask = 0;
   for(var Row = 0; Row < 12; Row++)
   {
      // Full paths only: this player loses clips kept in local variables.
      _root.PortPanel["Row" + Row]._visible = Row < Keys.length;
      if(Row >= Keys.length)
      {
         _root.PortPanel["Row" + Row]._x = -16384;
         continue;
      }
      var Slider = _root.PortSliderSpec(Keys[Row]) || _root.PortIndexedSlider(Keys[Row]);
      _root.PortPanel["Row" + Row].Value._x = Slider ? -16384 : 0;
      _root.PortPanel["Row" + Row].Left._x = Slider ? -16384 : -190;
      _root.PortPanel["Row" + Row].Right._x = Slider ? -16384 : 190;
      _root.PortPanel["Row" + Row].Slider._x = Slider ? 0 : -16384;
      if(Slider) Mask |= 1 << Row;
      if(!Split)
      {
         _root.PortPanel["Row" + Row]._x = 640;
         _root.PortPanel["Row" + Row]._y = 300 + Row * 70;
      }
      else if(Row < Split)
      {
         _root.PortPanel["Row" + Row]._x = 410;
         _root.PortPanel["Row" + Row]._y = 312 + Row * 56;
      }
      else
      {
         _root.PortPanel["Row" + Row]._x = 870;
         _root.PortPanel["Row" + Row]._y = 312 + (Row - Split) * 56;
      }
   }
   _root.PortSliderMask = Mask;
   _root.PortPanel.ColumnLeft._visible = Split > 0;
   _root.PortPanel.ColumnRight._visible = Split > 0;
   if(_root.PortPanel.Movement)
   {
      _root.PortPanel.Movement._visible = _root.PortPage == 2 || _root.PortPage == 3;
      _root.PortPanel.Movement._x = _root.PortPanel.Movement._visible ? 960 : -16384;
   }
}
function PortRender()
{
   _root.PortEntry.Caption = _root.PortEntryCaption();
   if(!_root.PortPage)
   {
      _root.maxSelections = _root.PortOriginalSelections + 1;
      _root.PortEntry.Focus._visible = _root.selectorPos == _root.PortOriginalSelections;
      _root.PortEntry.Focus.gotoAndStop(2);
      return;
   }
   var Keys = _root.PortKeys;
   _root.maxSelections = Keys.length + 1;
   if(_root.selectorPos < -1 || _root.selectorPos >= _root.maxSelections) _root.selectorPos = -1;
   for(var Row = 0; Row < 12; Row++)
   {
      if(Row < Keys.length)
      {
         var Key = Keys[Row];
         var Caption = _root.PortCaption(Key);
         if(_root.PortSliderSpec(Key) || _root.PortIndexedSlider(Key))
         {
            _root.PortPanel["Row" + Row].Slider.Caption = Caption;
            _root.PortPanel["Row" + Row].Slider.Thumb._x = -126 + 252 * _root.PortSliderFraction(Key);
         }
         else _root.PortPanel["Row" + Row].Value.Caption = Caption;
      }
      // The left clip mirrors the glyph supported by the original text renderer.
      _root.PortPanel["Row" + Row].Left.Caption = ">";
      _root.PortPanel["Row" + Row].Right.Caption = ">";
      _root.PortPanel["Row" + Row].Focus._visible = _root.selectorPos == Row;
      _root.PortPanel["Row" + Row].Focus.gotoAndStop(2);
   }
   _root.PortPanel.Back.Focus._visible = _root.selectorPos == Keys.length && !_root.PortMovementFocused;
   _root.PortPanel.Back.Focus.gotoAndStop(2);
   _root.PortPanel.Back.Caption = _root.PortText("Back","Назад");
   if(_root.PortPanel.Movement)
   {
      _root.PortPanel.Movement.Focus._visible = _root.PortMovementFocused;
      _root.PortPanel.Movement.Focus.gotoAndStop(2);
      _root.PortPanel.Movement.Caption = _root.PortText("Sticks and gestures...","Стики и жесты...");
   }
   if(_root.PortPage == 3)
   {
      _root.PortPanel.Header = _root.PortText("ADDITIONAL PORT SETTINGS","ДОПОЛНИТЕЛЬНЫЕ НАСТРОЙКИ ПОРТА");
      _root.PortPanel.ColumnLeft.Caption = "";
      _root.PortPanel.ColumnRight.Caption = "";
   }
   else if(_root.PortPage == 1)
   {
      _root.PortPanel.Header = _root.PortText("ADDITIONAL GRAPHICS SETTINGS","ДОПОЛНИТЕЛЬНЫЕ НАСТРОЙКИ ГРАФИКИ");
      _root.PortPanel.ColumnLeft.Caption = "";
      _root.PortPanel.ColumnRight.Caption = "";
   }
   else if(_root.PortPage == 6)
   {
      _root.PortPanel.Header = _root.PortText("STICKS AND GESTURES","СТИКИ И ЖЕСТЫ");
      _root.PortPanel.ColumnLeft.Caption = _root.PortText("STICKS","СТИКИ");
      _root.PortPanel.ColumnRight.Caption = _root.PortText("PORT LAYOUT","СХЕМА ПОРТА");
   }
   else if(_root.PortPage == 5)
   {
      _root.PortPanel.Header = _root.PortText("GAME AND FIXES","ИГРА И ИСПРАВЛЕНИЯ");
      _root.PortPanel.ColumnLeft.Caption = "";
      _root.PortPanel.ColumnRight.Caption = "";
   }
   else if(_root.PortPage == 4)
   {
      _root.PortPanel.Header = _root.PortText("INPUT AND PROMPTS","ВВОД И ПОДСКАЗКИ");
      _root.PortPanel.ColumnLeft.Caption = "";
      _root.PortPanel.ColumnRight.Caption = "";
   }
   else
   {
      _root.PortPanel.Header = _root.PortText("TOUCH CONTROLS","СЕНСОРНОЕ УПРАВЛЕНИЕ");
      _root.PortPanel.ColumnLeft.Caption = _root.PortText("LOOK","ОБЗОР");
      _root.PortPanel.ColumnRight.Caption = _root.PortText("BUTTONS","КНОПКИ");
   }
   if(_root.PortInterfaceScale >= 1.2) _root.PortPanel.Header = "";
   _root.PortPanel.Status = _root.PortStatus != "" ? _root.PortStatus : (_root.PortPage == 6 ?
      _root.PortText("Fixed sticks start near the corner.",
         "Фиксированный стик находится в углу.") : (_root.PortPage == 5 ?
      _root.PortText("60 Hz physics is smoother and costs CPU. The fixes are on by default.",
         "Физика 60 Гц плавнее, но нагружает CPU. Исправления включены по умолчанию.") : (_root.PortPage == 4 ?
      _root.PortText("Tap screen center to use; hold it to hack. Changes are saved automatically.",
         "Касание центра — действие; удержание — взлом. Изменения сохраняются сразу.") : (_root.PortPage == 3 ?
      _root.PortText("Choose a section. Changes are saved automatically.","Выберите раздел. Изменения сохраняются сразу.") : (_root.PortPage == 1 ?
      _root.PortText("Anisotropy applies after a restart.","Анизотропия применяется после перезапуска.") :
      _root.PortText("Health gauge: tap for a first aid kit, hold for more. Changes are saved automatically.",
         "Шкала здоровья: касание — аптечка, удержание — меню Еще. Изменения сохраняются сразу."))))));
}
function PortMovementFocus()
{
   if(_root.PortPage != 2 && _root.PortPage != 3) return;
   _root.selectorPos = _root.PortKeys.length;
   _root.PortMovementFocused = true;
   _root.PortPointerTarget = 37;
   _root.PortRender();
}
function PortOpenMovement()
{
   if(_root.PortPage != 2 && _root.PortPage != 3) return;
   _root.PortMovementParent = _root.PortPage;
   _root.PortOpenSection(6);
}
function PortFocus(Row, PointerTarget)
{
   if(!_root.PortPage || _root.PortSliderRow >= 0 || Row < -1 || Row > _root.PortKeys.length) return;
   _root.PortMovementFocused = false;
   _root.selectorPos = Row;
   _root.PortPointerTarget = PointerTarget;
   _root.PortRender();
}
function PortStockGraphicsFocus()
{
   if(_root._currentframe != _root.SubOptionsScreen1 || _root.PortPage) return;
   for(var Row = 0; Row <= 14; Row++)
   {
      var Slider = Row == 8 || Row == 9 || Row == 10 || Row == 11;
      var Control = _root[(Slider ? "DoubleTab" : "SingleTab") + Row];
      if(Control != undefined) Control._alpha = Row == _root.selectorPos ? 100 : 68;
   }
}
function PortBlur(PointerTarget)
{
   if(_root.PortPointerTarget == PointerTarget) _root.PortFocus(-1);
}
// Integer units keep the new decimal steps exact. A saved value is used at
// its original precision until the player moves the slider.
function PortSliderSpec(Key)
{
   return _root.PortSliderSpecs[Key];
}
function PortIndexedSlider(Key)
{
   return Key == "fpsLimit" || Key == "renderScale" || Key == "anisotropy" || Key == "physicsRate";
}
function PortSliderValue(Key)
{
   if(_root.PortSliderRow >= 0 && _root.PortKeys[_root.PortSliderRow] == Key)
      return _root.PortSliderPreview;
   var Value = _root.PortValues[Key];
   var NumberValue = Number(Value);
   if(String(Value) != "Undefined" && String(Value) != "undefined" && !isNaN(NumberValue))
   {
      if(Key == "renderScale" && _root.PortRenderScales && _root.PortRenderScales.length > 0)
         return _root.PortRenderScales[_root.PortRenderIndex(Value)];
      return Value;
   }
   var Spec = _root.PortSliderSpec(Key);
   if(Spec) return Spec[3] / Spec[2];
   if(_root.PortIndexedSlider(Key)) return Key == "renderScale" ? 100 : Key == "physicsRate" ? 30 : 0;
   return Value;
}
function PortSliderIndex(Choices, Value)
{
   // Keep progress independent of the embedded player's arithmetic helpers.
   var Index = 0;
   while(Index < Choices.length - 1 && Number(Choices[Index]) < Value) Index++;
   if(Index > 0 && Value - Number(Choices[Index - 1]) <= Number(Choices[Index]) - Value) return Index - 1;
   return Index;
}
function PortSliderFraction(Key)
{
   var Value = Number(_root.PortSliderValue(Key));
   var Spec = _root.PortSliderSpec(Key);
   if(Spec) return Math.max(0,Math.min(1,(Value * Spec[2] - Spec[0]) / (Spec[1] - Spec[0])));
   var Choices = _root.PortChoices(Key);
   return _root.PortSliderIndex(Choices,Value) / Math.max(1,Choices.length - 1);
}
function PortSliderPress(Row)
{
   if(!_root.PortPage || Row >= _root.PortKeys.length) return;
   var Key = _root.PortKeys[Row];
   if(!_root.PortSliderSpec(Key) && !_root.PortIndexedSlider(Key)) return;
   _root.PortFocus(Row,Row * 3);
   _root.PortSliderPreview = _root.PortSliderValue(Key);
   _root.PortSliderRow = Row;
   _root.PortSliderTrack();
   _root.PortRender();
}
function PortSliderTrack()
{
   var Row = _root.PortSliderRow;
   if(Row < 0) return;
   var T = Math.max(0,Math.min(1,(_root._xmouse - _root.PortPanel["Row" + Row]._x + 126) / 252));
   if(isNaN(T)) return;
   var Key = _root.PortKeys[Row];
   var Spec = _root.PortSliderSpec(Key);
   if(Spec) _root.PortSliderPreview = (Spec[0] + Math.round(T * (Spec[1] - Spec[0]))) / Spec[2];
   else
   {
      var Choices = _root.PortChoices(Key);
      _root.PortSliderPreview = Choices[Math.round(T * (Choices.length - 1))];
   }
}
function PortSliderCommit(Key, Value)
{
   if(!isNaN(Number(Value)) && Number(Value) != Number(_root.PortSliderValue(Key)))
      fscommand("PortSettings",Key + "=" + Value);
}
function PortSliderRelease()
{
   var Row = _root.PortSliderRow;
   if(Row < 0) return;
   _root.PortSliderTrack();
   _root.PortSliderRow = -1;
   _root.PortSliderCommit(_root.PortKeys[Row],_root.PortSliderPreview);
   _root.PortRender();
}
function PortSliderStep(Key, Direction)
{
   var Value = Number(_root.PortSliderValue(Key));
   var Spec = _root.PortSliderSpec(Key);
   if(Spec)
   {
      var Units = Value * Spec[2];
      var Step = Direction > 0 ? Math.floor(Units + .000001) + 1 : Math.ceil(Units - .000001) - 1;
      _root.PortSliderCommit(Key,Math.max(Spec[0],Math.min(Spec[1],Step)) / Spec[2]);
      return;
   }
   var Choices = _root.PortChoices(Key);
   var Index = _root.PortSliderIndex(Choices,Value) + Direction;
   _root.PortSliderCommit(Key,Choices[Math.max(0,Math.min(Choices.length - 1,Index))]);
}
function PortAdjust(Row, Direction)
{
   if(!_root.PortPage) return;
   var Key = _root.PortKeys[Row];
   if(_root.PortSliderRow >= 0) return;
   if(_root.PortSliderSpec(Key) || _root.PortIndexedSlider(Key))
   {
      _root.PortSliderStep(Key,Direction);
      return;
   }
   if(Key == "graphicsSettings" || Key == "controlSettings" || Key == "inputSettings" || Key == "gameSettings")
   {
      _root.PortOpenSection(Key == "graphicsSettings" ? 1 : (Key == "controlSettings" ? 2 : (Key == "gameSettings" ? 5 : 4)));
      return;
   }
   if(Key == "editLayout" || Key == "resetLayout")
   {
      if(Key == "editLayout" && _root.bInMainMenu)
      {
         _root.PortStatus = _root.PortText("Enter the game before positioning controls.","Войдите в игру, чтобы расположить кнопки.");
         return;
      }
      fscommand("PortSettings",Key + "=1");
      _root.PortStatus = Key == "editLayout" ? _root.PortText("Return to the game to edit buttons.","Вернитесь в игру, чтобы настроить кнопки.") : _root.PortText("Button layout reset.","Раскладка кнопок сброшена.");
      if(Key == "editLayout") fscommand("ResumeSelected");
      return;
   }
   var Choices = _root.PortChoices(Key);
   var Current = _root.PortValues[Key];
   var Position = 0;
   var Distance = 100000;
   for(var Index = 0; Index < Choices.length; Index++)
   {
      if(Choices[Index] == Current) { Position = Index; break; }
      if(Key != "renderer" && Math.abs(Number(Choices[Index]) - Number(Current)) < Distance)
      {
         Position = Index;
         Distance = Math.abs(Number(Choices[Index]) - Number(Current));
      }
   }
   Position = (Position + Direction + Choices.length) % Choices.length;
   if(Key == "hdr") _root.PortStatus = Choices[Position] == "0" ? _root.PortText("Without HDR: deeper blacks and more contrast, no haze.","Без HDR: глубже черный и выше контраст, без дымки.") : "";
   if(Key == "fixScrounger") _root.PortStatus = Choices[Position] == "1" ? _root.PortText("Search again (Scrounger) only re-rolls empty containers: no lost quest items.",
      "Обыскать еще (Scrounger) - только пустые: квестовые предметы не пропадут.") :
      _root.PortText("Original: a re-roll can delete items, Langford's safe included.","Оригинал: повторный обыск может удалить предметы, и в сейфе Лэнгфорда.");
   if(Key == "cutsceneFps") _root.PortStatus = _root.PortText("Above 60 FPS the original cutscenes can be misframed.","Выше 60 FPS оригинальные ролики могут сбиваться в кадре.");
   if(Key == "mouseRaw") _root.PortStatus = _root.PortText("For a connected mouse; turning it off applies from the next level.","Для подключенной мыши; выключение — со следующего уровня.");
   if(Key == "touchStickVisibility") _root.PortStatus = _root.PortText("The stick works even when hidden.",
      "Стик работает, даже когда скрыт.");
   if(Key == "touchStaticStick") _root.PortStatus = _root.PortText("Turn off to start the stick where you touch.",
      "Если выключить, центр стика будет в точке касания.");
   if(Key == "padLookAcceleration") _root.PortStatus = _root.PortText("Push the gamepad's right stick farther to turn faster.",
      "Чем сильнее отклонён правый стик геймпада, тем быстрее поворот.");
   if(Key == "touchSwipeSwitch") _root.PortStatus = _root.PortText("Swipe Reload sideways for weapons or vertically for plasmids. Swipe farther to skip items.",
      "По кнопке перезарядки вбок — оружие, по вертикали — плазмиды. Длинный жест пропускает несколько предметов.");
   if(Key == "touchContextUse") _root.PortStatus = _root.PortText("Show the Use button only near objects you can use or hack.",
      "Кнопка действия видна только у объектов, с которыми можно взаимодействовать.");
   if(Key == "touchDiary") _root.PortStatus = _root.PortText("Play the oldest unread audio diary. Move the button in the layout editor.",
      "Воспроизвести первый непрослушанный дневник. Кнопку можно переместить в редакторе.");
   if(Key == "reloadDoubleTap") _root.PortStatus = _root.PortText("A quick second tap switches weapon and plasmid, like the switch button. One tap still reloads.",
      "Быстрое второе касание переключает оружие и плазмид, как кнопка смены. Одно касание перезаряжает.");
   if(Key == "touchWeaponBar") _root.PortStatus = _root.PortText("Port controls: the bottom tab chooses a weapon or plasmid.",
      "Режим «Порт»: вкладка внизу экрана открывает выбор оружия и плазмидов.");
   fscommand("PortSettings",Key + "=" + Choices[Position]);
   fscommand("TriggerEffectEvent","Event=UIFrontEndAccepted, Tag=");
}
function PortShow(Page)
{
   _root.PortSliderRow = -1;
   _root.PortSliderMask = 0;
   _root.PortPointerTarget = undefined;
   _root.PortMovementFocused = false;
   _root.PortPage = Page;
   _root.PortStatus = "";
   for(var Index = 0; Index < _root.PortOriginalNames.length; Index++)
   {
      _root[_root.PortOriginalNames[Index]]._visible = Page == 0;
   }
   _root.PortEntry._visible = Page == 0;
   // This player still hit-tests descendants of an invisible parent clip.
   _root.PortPanel._x = Page == 0 ? -16384 : 0;
   _root.PortPanel._visible = Page != 0;
   if(!Page)
   {
      _root.maxSelections = _root.PortOriginalSelections;
      _root.ResetList();
      _root.PortRender();
      return;
   }
   _root.PortKeys = _root.PortSectionKeys(Page);
   _root.maxSelections = _root.PortKeys.length + 1;
   _root.selectorPos = -1;
   _root.ScrollBar0._visible = false;
   _root.PortLayout();
   _root.PortRender();
   fscommand("PortSettings",Page == 6 ? "refreshMovement" : "refresh");
}
function AcceptOrSelect()
{
   if(!_root.PortPage)
   {
      if(_root.selectorPos == _root.PortOriginalSelections) _root.PortEnterFromFooter();
      else _root.PortOriginal_AcceptOrSelect();
      return;
   }
   if(_root.selectorPos < 0) return;
   if(_root.PortMovementFocused) { _root.PortOpenMovement(); return; }
   if(_root.selectorPos == _root.PortKeys.length) _root.CancelOrExit();
   else
   {
      var Key = _root.PortKeys[_root.selectorPos];
      if(!_root.PortSliderSpec(Key) && !_root.PortIndexedSlider(Key)) _root.PortAdjust(_root.selectorPos,1);
   }
}
function CancelOrExit()
{
   if(!_root.PortPage) { _root.PortOriginal_CancelOrExit(); return; }
   _root.PortSliderRow = -1;
   fscommand("TriggerEffectEvent","Event=UIFrontEndBack, Tag=");
   if(_root.PortPage == 6) { _root.PortOpenSection(_root.PortMovementParent); return; }
   if(_root.PortFromAdditional)
   {
      if(_root.PortPage != 3) _root.PortOpenSection(3);
      else { _root.PortFromAdditional = false; _root.SwitchToPCOptionsScreen(); }
      return;
   }
   _root.PortShow(0);
}
function UIHighlightLeft()
{
   if(!_root.PortPage)
   {
      if(_root.selectorPos != _root.PortOriginalSelections) _root.PortOriginal_UIHighlightLeft();
   }
   else if(_root.PortMovementFocused) _root.PortFocus(_root.PortKeys.length);
   else if(_root.selectorPos >= 0 && _root.selectorPos < _root.PortKeys.length) _root.PortAdjust(_root.selectorPos,-1);
}
function UIHighlightUp()
{
   if(_root._currentframe != _root.PortSectionFrame || !_root.PortPage) _root.PortOriginal_UIHighlightUp();
   else _root.PortFocus(_root.selectorPos <= 0 ? _root.PortKeys.length : _root.selectorPos - 1);
}
function UIHighlightDown()
{
   if(_root._currentframe != _root.PortSectionFrame || !_root.PortPage) _root.PortOriginal_UIHighlightDown();
   else _root.PortFocus((_root.selectorPos + 1) % _root.maxSelections);
}
function UIHighlightRight()
{
   if(!_root.PortPage)
   {
      if(_root.selectorPos != _root.PortOriginalSelections) _root.PortOriginal_UIHighlightRight();
   }
   else if(_root.selectorPos == _root.PortKeys.length && _root.PortPanel.Movement && _root.PortPanel.Movement._visible)
      _root.PortMovementFocus();
   else if(_root.selectorPos >= 0 && _root.selectorPos < _root.PortKeys.length) _root.PortAdjust(_root.selectorPos,1);
}
function OnEnterFrame()
{
   if(_root.PortMenuLayout) _root.PortMenuLayout();
   _root.PortStockGraphicsFocus();
   if(_root.PortSliderRow >= 0) _root.PortSliderTrack();
   _root.PortRender();
   if(!_root.PortPage) _root.PortOriginal_OnEnterFrame();
}
_root.PortSliderSpecs = new Object();
_root.PortSliderSpecs.playerFov = [55,120,1,75];
_root.PortSliderSpecs.weaponFov = [40,100,1,60];
_root.PortSliderSpecs.uiScale = [100,150,100,100];
_root.PortSliderSpecs.touchSensitivity = [4,300,100,22];
_root.PortSliderSpecs.touchGyroSensitivity = [10,500,100,100];
_root.PortSliderSpecs.touchScale = [65,160,100,100];
_root.PortSliderSpecs.touchOpacity = [20,100,100,65];
_root.PortSliderSpecs.iosUiScale = [50,200,100,100];
_root.PortSliderSpecs.hapticStrength = [0,100,100,100];
_root.PortSliderSpecs.touchStickDeadZone = [0,40,1,12];
_root.PortValues = new Object();
_root.PortFpsChoices = ["0"];
_root.PortPage = 0;
_root.PortSectionFrame = _root._currentframe;
_root.PortEntry.Caption = _root.PortEntryCaption();
_root.PortShow(_root.PortRequested == _root.PortSectionPage || (_root.PortRequested == 3 || _root.PortRequested == 4 || _root.PortRequested == 5 || _root.PortRequested == 6) ? _root.PortRequested : 0);
_root.PortRequested = 0;

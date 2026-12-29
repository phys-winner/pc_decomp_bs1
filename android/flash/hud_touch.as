function PortContextBit(Type)
{
   if(Type == "UseFocus") return 1;
   if(Type == "HackFocus") return 2;
   if(Type == "GathererSaveFocus") return 4;
   if(Type == "GathererKillFocus") return 8;
   if(Type == "ReRollFocus") return 16;
   return 0;
}
function PortPublishContext()
{
   var Flags = _root.PortContextFlags;
   if(!(Flags >= 0 && Flags <= 31)) Flags = 0;
   fscommand("PortTouchContext",String(Flags));
}
function PortContextMessage(Msg)
{
   // This Flash player renders missing values as "Undefined" and does not compare them like JavaScript undefined.
   var Text = String(Msg);
   if(Text == "Undefined" || Text == "undefined" || Text == "Null" || Text == "null") return "";
   return Text;
}
function PortRememberContext(Type, Msg)
{
   var Bit = _root.PortContextBit(Type);
   if(Bit == 0) return;
   Msg = _root.PortContextMessage(Msg);
   _root["PortOriginal_" + Type] = Msg;
   var Before = _root.PortContextFlags;
   if(!(Before >= 0 && Before <= 31)) Before = 0;
   _root.PortContextFlags = Msg != "" ? Before | Bit : Before & ~Bit;
   if(_root.PortContextFlags != Before) _root.PortPublishContext();
}
function PortPrompt(Type, Msg)
{
   if(_root.PortContextBit(Type) == 0) return Msg;
   var Text = _root.PortContextMessage(Msg);
   var Mode = _root.PortTouchPromptMode;
   if(Mode == 0 || Text == "") return Text;
   var KeyStart = -1;
   var Begin = 0;
   var Next = Text.indexOf(" (");
   // Original indexOf's second argument counts UTF-8 bytes; substring keeps Cyrillic offsets consistent.
   while(Next >= 0)
   {
      KeyStart = Begin + Next;
      Begin = KeyStart + 2;
      Next = Text.substring(Begin).indexOf(" (");
   }
   if(KeyStart >= 0 && Text.substring(Text.length - 1) == ")") Text = Text.substring(0,KeyStart);
   if(Mode == 4) return Text;
   // HUDRadial already draws Button_A alongside actionLabel. Do not append
   // a second private-use A to the localized string in the imported font.
   if(Mode == 2 && Type == "UseFocus" && _root.PortRadialUseIcon == 1) return Text;
   var Russian = _root.PortTouchLanguage == "rus";
   var Hack = Type == "HackFocus" || Type == "GathererKillFocus";
   var Rescue = Type == "GathererSaveFocus";
   // Russian action labels can resolve to the imported Cyrillic font, not
   // the embedded HUD font with controller glyphs. Use normal letters there.
   if(Mode == 2 && Russian) return Text + (Type == "UseFocus" ? " (A)" : Hack ? " (X)" : Rescue ? " (Y)" : " (RT)");
   // Private-use glyphs baked into both HUD movies by patch_hud_layout.py.
   if(Mode == 2) return Text + (Type == "UseFocus" ? " \uE063" : Hack ? " \uE064" : Rescue ? " \uE065" : " (RT)");
   if(Mode == 3)
   {
      if(Type == "UseFocus") return Text + " \uE060";
      if(Hack) return Text + " \uE061";
      if(Rescue) return Text + " \uE062";
      return Text + " (R2)";
   }
   if(Type == "UseFocus") return Text + (Russian ? " (тап по центру)" : " (tap screen center)");
   if(Type == "HackFocus") return Text + (Russian ? " (удерживайте центр)" : " (hold screen center)");
   if(Type == "GathererSaveFocus") return Text + (Russian ? " (кнопка Спасти)" : " (Rescue button)");
   if(Type == "GathererKillFocus") return Text + (Russian ? " (кнопка Собрать)" : " (Harvest button)");
   return Text + (Russian ? " (кнопка Обыскать)" : " (Search again button)");
}
function PortTouchPrompts(Mode, Language)
{
   _root.PortTouchPromptMode = Number(Mode);
   _root.PortTouchLanguage = Language;
   if(_root.PortTouchPromptMode == 4) _root.HandsIcons._visible = false;
   var Types = ["UseFocus","HackFocus","GathererSaveFocus","GathererKillFocus","ReRollFocus"];
   for(var Index = 0; Index < Types.length; Index++)
   {
      var Type = Types[Index];
      var Original = _root.PortContextMessage(_root["PortOriginal_" + Type]);
      if(Original != "") _root.HUDMessage(Type,Original);
   }
   if(_root.PortLayout != undefined) _root.PortLayout();
   _root.PortAmmoCounts();
   _root.PortPublishContext();
}
_root.PortContextFlags = 0;
_root.PortTouchPromptMode = 0;
_root.PortTouchLanguage = "int";
_root.PortOriginal_UseFocus = "";
_root.PortOriginal_HackFocus = "";
_root.PortOriginal_GathererSaveFocus = "";
_root.PortOriginal_GathererKillFocus = "";
_root.PortOriginal_ReRollFocus = "";

function PortIosSelect(Category, ClassName)
{
   if(Category == "weapon") fscommand("SelectWeapon", "class=" + ClassName);
   else if(Category == "plasmid") fscommand("SelectPlasmid", "class=" + ClassName);
   else if(Category == "eve" && ClassName == "BioAmmoHypo") fscommand("UseHypo", "class=BioAmmoHypo");
}

function AmmoSelectionMenu(Direction)
{
   _root.PortOriginalAmmoSelectionMenu(Direction);
   if(_root.PortTouchPromptMode == 4)
   {
      _root.AmmoButtonReleased();
      _root.ResetAmmoMenu();
   }
}

function PortAmmoCounts()
{
   if(_root.ammoScrollBar == undefined) return;
   // The compact iOS panel keeps only SelectedAmmoIcon's counter.
   for(var Index = 0; Index < 3; Index++)
   {
      var Menu = _root.ammoScrollBar["ammoMenu" + Index];
      if(Menu != undefined && Menu.count != undefined) Menu.count._visible = _root.PortTouchPromptMode != 4;
   }
}

// A touch release can coincide with ResetWeaponMenu after the selected item changes.
// Finish from the native radial's chosen class even if that reset cleared its active flag.
function PortTouchRadialEnd(Row)
{
   // Legacy touch completion must use the category already latched by Drive.
   if(_root.PortAutoSwapSaved == true) _root.PortTouchRadialClose("1");
}

// Stop icon frames before they reach the frame that ForcePauses the game.
function PortRadialStopIcons()
{
   if(_root.HandsIcons == undefined) return;
   var WeaponBar = _root.HandsIcons.weaponScrollBar;
   var AbilityBar = _root.HandsIcons.abilityScrollBar;
   var Index = 0;
   if(WeaponBar != undefined)
   {
      var Count = WeaponBar.slotsFilled;
      if(!(Count >= 0)) Count = 0;
      while(Index < Count)
      {
         var Icon = WeaponBar["wpnMenu" + Index];
         if(Icon != undefined) Icon.gotoAndStop(1);
         Index++;
      }
   }
   Index = 0;
   if(AbilityBar != undefined)
   {
      var AbilityCount = AbilityBar.slotsFilled;
      if(!(AbilityCount >= 0)) AbilityCount = 0;
      while(Index < AbilityCount)
      {
         var AbilityIcon = AbilityBar["abilityMenu" + Index];
         if(AbilityIcon != undefined) AbilityIcon.gotoAndStop(1);
         Index++;
      }
   }
}
function PortTouchRadialSilence()
{
   _root.RBWasReleased = true;
   _root.LBWasReleased = true;
   _root.weaponSelectedByRadial = false;
   _root.abilitySelectedByRadial = false;
   _root.weaponSelectedByDirection = false;
   _root.abilitySelectedByDirection = false;
   _root.weaponScrollActive = false;
   _root.abilityScrollActive = false;
   _root.weaponScrollCycling = false;
   _root.abilityScrollCycling = false;
   _root.SwitchingHands = false;
   if(_root.HandsIcons != undefined)
   {
      _root.HandsIcons._visible = false;
      _root.HandsIcons._alpha = 0;
   }
   _root.PortRadialStopIcons();
   fscommand("RunConsoleCommand","Command=UnKillLook");
   fscommand("RunConsoleCommand","Command=ForceUnPause");
}
// Mode "1" is the plasmid wheel. A touch gesture owns one category until close.
function PortTouchRadialDrive(Mode)
{
   if(_root.PortAutoSwapSaved != true)
   {
      _root.PortAutoSwapWas = _root.AutoSwap;
      _root.PortAutoSwapSaved = true;
      _root.PortTouchRadialMode = Number(Mode) == 1 ? "1" : "0";
   }
   // Retail AutoSwap opens the opposite category and SwitchHandModes. Touch
   // chooses only within the equipped category; physical input is restored on close.
   _root.AutoSwap = false;
   var Want = _root.PortTouchRadialMode;
   if(_root.PortRadialAttempt != Want)
   {
      if(_root.weaponScrollActive || _root.abilityScrollActive) _root.PortTouchRadialSilence();
      var Opened = false;
      var Filled = 0;
      var Known = false;
      if(Want == "1")
      {
         _root.OpenAbilityMenu();
         Opened = _root.abilityScrollActive;
         if(_root.HandsIcons != undefined && _root.HandsIcons.abilityScrollBar != undefined)
         {
            Filled = _root.HandsIcons.abilityScrollBar.slotsFilled;
            Known = true;
         }
      }
      else
      {
         _root.OpenWeaponMenu();
         Opened = _root.weaponScrollActive;
         if(_root.HandsIcons != undefined && _root.HandsIcons.weaponScrollBar != undefined)
         {
            Filled = _root.HandsIcons.weaponScrollBar.slotsFilled;
            Known = true;
         }
      }
      if(Opened || (Known && (Filled == 0 || Filled == 1))) _root.PortRadialAttempt = Want;
   }
   _root.weaponScrollCycling = false;
   _root.abilityScrollCycling = false;
   _root.PortRadialSkipOpen();
}
// The icon's frame 7 starts the wheel and pauses. Frames 2-6 are only the open tween.
function PortRadialSkipOpen()
{
   if(_root.HandsIcons == undefined) return;
   var Bar = undefined;
   var Prefix = "";
   if(_root.weaponScrollActive && _root.HandsIcons.weaponScrollBar != undefined)
   {
      Bar = _root.HandsIcons.weaponScrollBar;
      Prefix = "wpnMenu";
   }
   else if(_root.abilityScrollActive && _root.HandsIcons.abilityScrollBar != undefined)
   {
      Bar = _root.HandsIcons.abilityScrollBar;
      Prefix = "abilityMenu";
   }
   if(Bar == undefined) return;
   var Count = Bar.slotsFilled;
   if(!(Count >= 0)) return;
   var Index = 0;
   while(Index < Count)
   {
      var Icon = Bar[Prefix + Index];
      if(Icon != undefined && Icon._currentframe >= 2 && Icon._currentframe < 7) Icon.gotoAndPlay(7);
      Index++;
   }
}
// Commit "1" equips the highlighted slot. A second call does not equip or cycle.
function PortTouchRadialClose(Commit)
{
   if(Commit == "1")
   {
      if(_root.PortTouchRadialMode == "0" && _root.weaponScrollActive && _root.weaponSelectedByRadial && _root.weaponSelected != "Empty")
         _root.SelectedWeapon(_root.weaponSelected);
      else if(_root.PortTouchRadialMode == "1" && _root.abilityScrollActive && _root.abilitySelectedByRadial && _root.abilitySelected != "Empty")
         _root.SelectedAbility(_root.abilitySelected);
   }
   _root.PortTouchRadialSilence();
   if(_root.PortAutoSwapSaved == true) _root.AutoSwap = _root.PortAutoSwapWas;
   _root.PortAutoSwapSaved = false;
   _root.PortTouchRadialMode = "";
   _root.PortRadialAttempt = "";
}

// GMX's quality settings: a button under the video options' Advanced one, and its dialog

#include "vgui/quality.h"
#include "vgui/gmx_vgui.h"
#include "vgui/status.h"

#include "tier1/KeyValues.h"
#include "tier1/convar.h"
#include "tier1/strtools.h"
#include "vgui/IPanel.h"
#include "vgui/IScheme.h"
#include "vgui/ISurface.h"
#include "vgui/IVGui.h"
#include "vgui_controls/Button.h"
#include "vgui_controls/CheckButton.h"
#include "vgui_controls/Controls.h"
#include "vgui_controls/Divider.h"
#include "vgui_controls/Frame.h"
#include "vgui_controls/Label.h"
#include "vgui_controls/PHandle.h"
#include "vgui_controls/Panel.h"
#include "vgui_controls/Slider.h"

#include <cmath>

// last include
#include "tier0/memdbgon.h"

using namespace vgui;

namespace
{
	const char* const automaticName = "gmx_automatic_quality";

	struct Step
	{
		const char* text;
		float value;
	};

	const int mostSteps = 6;

	struct Setting
	{
		const char* label;
		const char* convar;
		// worst first, up to one with no text
		Step steps[mostSteps];
	};

	const Setting settings[] = {
		{"View distance", "gmx_view_distance", {{"4 km", 4}, {"8 km", 8}, {"16 km", 16}, {"32 km", 32}, {"64 km", 64}, {"Full", 0}}},
		{"Mesh detail", "gmx_mesh_detail", {{"Low", 0.5f}, {"Medium", 0.75f}, {"High", 1}, {"Best", 1.5f}}},
		{"Sun shadows", "gmx_sun_quality", {{"Off", 0}, {"Low", 1}, {"High", 2}, {"Best", 3}}},
		{"Lamp shadows", "gmx_lamp_shadows", {{"Off", 0}, {"2", 2}, {"4", 4}, {"8", 8}}},
		{"Sky and clouds", "gmx_sky_quality", {{"Off", 0}, {"Low", 1}, {"High", 2}, {"Best", 3}}},
		{"Water", "gmx_water_quality", {{"Low", 0}, {"High", 1}, {"Best", 2}}},
		{"Detail distance", "gmx_detail_distance", {{"Off", 0}, {"50%", 0.5f}, {"100%", 1}, {"150%", 1.5f}, {"200%", 2}}},
	};

	int StepCount(const Setting& setting)
	{
		int count = 0;
		while (count < mostSteps && setting.steps[count].text)
			++count;
		return count;
	}

	int NearestStep(const Setting& setting, float value)
	{
		int nearest = 0;
		for (int i = 1, count = StepCount(setting); i < count; ++i)
		{
			if (std::fabs(setting.steps[i].value - value) < std::fabs(setting.steps[nearest].value - value))
				nearest = i;
		}
		return nearest;
	}

	class FocusTaker
	{
	public:
		virtual void Focus(VPANEL control) = 0;
	};

	// Valve's OnRequestFocus tells a control's parent in a message, with the VPANEL as 32 bits
	template <class Control>
	class Focused : public Control
	{
	public:
		template <class... Args>
		Focused(FocusTaker* taker, Args... args) : Control(args...), m_taker(taker)
		{
		}

	protected:
		void OnRequestFocus(VPANEL, VPANEL) override
		{
			m_taker->Focus(this->GetVPanel());
		}

	private:
		FocusTaker* m_taker;
	};

	// a slider that stops at its steps
	class StepSlider : public Slider
	{
		DECLARE_CLASS_SIMPLE(StepSlider, Slider);

	public:
		StepSlider(Panel* parent, const char* name) : BaseClass(parent, name)
		{
			SetDragOnRepositionNob(true);
		}

		int EstimateValueAtPos(int x, int) override
		{
			int left, top, wide, tall;
			GetTrackRect(left, top, wide, tall);
			const float room = wide - _nobSize;
			return room > 0 ? _range[0] + (int)((x - left) / room * (_range[1] - _range[0]) + 0.5f) : _range[0];
		}

	protected:
		void ApplySchemeSettings(IScheme* scheme) override
		{
			BaseClass::ApplySchemeSettings(scheme);
			m_nob = GetFgColor();
			m_track = m_TrackColor;
		}

		void Paint() override
		{
			SetFgColor(IsEnabled() ? m_nob : m_DisabledTextColor1);
			DrawNob();
		}

		void PaintBackground() override
		{
			m_TrackColor = IsEnabled() ? m_track : m_DisabledTextColor2;
			BaseClass::PaintBackground();
		}

	private:
		Color m_nob, m_track;
	};

	class QualityDialog : public Frame, public FocusTaker
	{
		DECLARE_CLASS_SIMPLE(QualityDialog, Frame);

	public:
		QualityDialog(VPANEL over) : BaseClass(nullptr, "GmxQuality", false)
		{
			SetParent(over);
			MakePopup(false);
			// GameUI and the client each run their own animations, nobody runs this module's
			SetFadeEffectDisableOverride(true);
			SetTitle("GMX Quality", true);
			SetSizeable(false);
			SetMinimizeButtonVisible(false);
			SetMaximizeButtonVisible(false);
			SetMenuButtonVisible(false);
			SetDeleteSelfOnClose(true);

			m_automatic = new Focused<CheckButton>(this, this, "Automatic", "Automatic");
			m_card = new Label(this, "Card", "");
			m_card->SetContentAlignment(Label::a_east);
			char name[256];
			long long memory = 0;
			if (host->card(name, sizeof(name), &memory))
			{
				char text[300];
				if (memory)
					V_snprintf(text, sizeof(text), "%s, %d GB", name, (int)((memory + (1ll << 29)) >> 30));
				else
					V_strncpy(text, name, sizeof(text));
				m_card->SetText(text);
			}
			m_divider = new Divider(this, "Divider");
			m_worst = new Label(this, "Worst", "Worst");
			m_best = new Label(this, "Best", "Best");
			m_best->SetContentAlignment(Label::a_east);

			for (const Setting& setting : settings)
			{
				ConVarRef convar(setting.convar, true);
				if (!convar.IsValid())
					continue;
				Row& row = m_rows[m_count++];
				row.setting = &setting;
				row.name = new Label(this, "Name", setting.label);
				row.slider = new Focused<StepSlider>(this, this, setting.convar);
				row.slider->SetRange(0, StepCount(setting) - 1);
				row.slider->SetValue(NearestStep(setting, convar.GetFloat()), false);
				row.slider->AddActionSignalTarget(this);
				row.value = new Label(this, "Value", "");
			}
			m_ok = new Focused<Button>(this, this, "OK", "#GameUI_OK", this, "OK");
			m_cancel = new Focused<Button>(this, this, "Cancel", "#GameUI_Cancel", this, "Close");
			m_ok->SetContentAlignment(Label::a_center);
			m_cancel->SetContentAlignment(Label::a_center);

			m_automatic->SetSelected(ConVarRef(automaticName).GetInt() == 1);
			m_automatic->AddActionSignalTarget(this);
			GetFocusNavGroup().SetDefaultButton(m_ok);
			ShowRows();
			SetSize(Scaled(482), Scaled(bodyTop + rowTall * m_count + 56));
		}

		void Focus(VPANEL control) override
		{
			GetFocusNavGroup().SetCurrentFocus(control, 0);
		}

		MESSAGE_FUNC_PTR(OnCheckButtonChecked, "CheckButtonChecked", panel)
		{
			ShowRows();
		}

		MESSAGE_FUNC_PTR(OnSliderMoved, "SliderMoved", panel)
		{
			ShowRows();
		}

	protected:
		// its own, the dialog behind it isn't told
		void OnRequestFocus(VPANEL, VPANEL) override
		{
		}

		void OnCommand(const char* command) override
		{
			if (V_stricmp(command, "OK"))
				return BaseClass::OnCommand(command);
			ConVarRef automatic(automaticName);
			if (m_automatic->IsSelected())
				automatic.SetValue(1);
			else
			{
				automatic.SetValue(0);
				for (int i = 0; i < m_count; ++i)
				{
					// a value from the console stays while its slider wasn't moved off it
					const Setting& setting = *m_rows[i].setting;
					ConVarRef convar(setting.convar);
					const int at = m_rows[i].slider->GetValue();
					const float value = setting.steps[at].value;
					if (at == NearestStep(setting, convar.GetFloat()))
						continue;
					if (value == (int)value)
						convar.SetValue((int)value);
					else
						convar.SetValue(value);
				}
			}
			Close();
		}

		void PerformLayout() override
		{
			BaseClass::PerformLayout();
			int wide, tall;
			GetSize(wide, tall);
			const int side = Scaled(22), right = wide - side, line = Scaled(24), column = Scaled(148), values = Scaled(74);
			const int sliderWide = right - values - Scaled(12) - column;
			m_automatic->SetBounds(side - Scaled(6), Scaled(40), Scaled(120), line);
			m_card->SetBounds(side + Scaled(120), Scaled(40), right - side - Scaled(120), line);
			m_divider->SetBounds(side, Scaled(72), right - side, 2);
			// the track is shorter than its slider by a nob
			m_worst->SetBounds(column, Scaled(80), Scaled(80), Scaled(20));
			m_best->SetBounds(column + sliderWide - Scaled(80) - 8, Scaled(80), Scaled(80), Scaled(20));
			for (int i = 0; i < m_count; ++i)
			{
				const int y = Scaled(bodyTop + rowTall * i);
				m_rows[i].name->SetBounds(side, y, column - side, line);
				m_rows[i].slider->SetBounds(column, y + (line - 20) / 2, sliderWide, 20);
				m_rows[i].value->SetBounds(right - values, y, values, line);
			}
			const int button = Scaled(80), bottom = tall - Scaled(20) - line;
			m_cancel->SetBounds(right - button, bottom, button, line);
			m_ok->SetBounds(right - 2 * button - Scaled(8), bottom, button, line);
		}

	private:
		static const int bodyTop = 102, rowTall = 28;

		struct Row
		{
			const Setting* setting;
			Label* name;
			StepSlider* slider;
			Label* value;
		};

		int Scaled(int value)
		{
			return IsProportional() ? vgui::scheme()->GetProportionalScaledValueEx(GetScheme(), value) : value;
		}

		// automatic's picks while it's on, for the player to go on from when it's turned off
		void ShowRows()
		{
			const bool automatic = m_automatic->IsSelected();
			for (int i = 0; i < m_count; ++i)
			{
				Row& row = m_rows[i];
				float picked;
				if (automatic && host->picked(row.setting->convar, &picked))
					row.slider->SetValue(NearestStep(*row.setting, picked), false);
				row.name->SetEnabled(!automatic);
				row.slider->SetEnabled(!automatic);
				row.value->SetEnabled(!automatic);
				row.value->SetText(row.setting->steps[row.slider->GetValue()].text);
			}
		}

		CheckButton* m_automatic;
		Label* m_card;
		Divider* m_divider;
		Label* m_worst;
		Label* m_best;
		Row m_rows[sizeof(settings) / sizeof(settings[0])];
		int m_count = 0;
		Button* m_ok;
		Button* m_cancel;
	};

	VPANEL FindChild(VPANEL panel, const char* wanted, int depth)
	{
		for (int i = 0, n = ipanel()->GetChildCount(panel); i < n; ++i)
		{
			VPANEL child = ipanel()->GetChild(panel, i);
			const char* name = ipanel()->GetName(child);
			if (name && !V_strcmp(name, wanted))
				return child;
			if (depth > 1)
			{
				if (VPANEL found = FindChild(child, wanted, depth - 1))
					return found;
			}
		}
		return 0;
	}

	// goes without the keyboard, for the same reason
	class OpenButton : public Button
	{
		DECLARE_CLASS_SIMPLE(OpenButton, Button);

	public:
		OpenButton(Panel* target) : BaseClass(nullptr, "GmxButton", "GMX...", target, "Open")
		{
		}

		void RequestFocus(int) override
		{
		}
	};

	// Keeps the button in the video options, which GameUI makes when they're first opened
	class QualityWatcher : public Panel
	{
		DECLARE_CLASS_SIMPLE(QualityWatcher, Panel);

	public:
		QualityWatcher() : BaseClass(nullptr, "GmxQualityWatcher")
		{
			SetParent(surface()->GetEmbeddedPanel());
			SetBounds(0, 0, 0, 0);
			SetPaintEnabled(false);
			SetPaintBackgroundEnabled(false);
			SetMouseInputEnabled(false);
			SetKeyBoardInputEnabled(false);
			ivgui()->AddTickSignal(GetVPanel(), 100);
		}

	protected:
		void OnTick() override
		{
			// GameUI's own panel, there from the start: engine.dll's static panel, its one for GameUI, then this. Its dialogs
			// are its children
			VPANEL base = m_base ? ivgui()->HandleToPanel(m_base) : 0;
			if (!base)
			{
				base = FindChild(surface()->GetEmbeddedPanel(), "BaseGameUIPanel", 4);
				if (!base)
					return;
				m_base = ivgui()->PanelToHandle(base);
			}
			VPANEL options = FindChild(base, "OptionsDialog", 1);
			if (!options || !ipanel()->IsVisible(options))
				return;
			VPANEL advanced = m_advanced ? ivgui()->HandleToPanel(m_advanced) : 0;
			if (!advanced)
			{
				advanced = FindChild(options, "AdvancedButton", 4);
				if (!advanced)
					return;
				m_advanced = ivgui()->PanelToHandle(advanced);
			}
			VPANEL page = ipanel()->GetParent(advanced);
			Button* button = static_cast<Button*>(m_button.Get());
			if (!button || button->GetVParent() != page)
			{
				button = new OpenButton(this);
				button->SetParent(page);
				m_button = button;
			}
			int x, y, wide, tall;
			ipanel()->GetPos(advanced, x, y);
			ipanel()->GetSize(advanced, wide, tall);
			button->SetBounds(x, y + tall + 4, wide, tall);
			m_options = ivgui()->PanelToHandle(options);
		}

		void OnCommand(const char* command) override
		{
			if (V_stricmp(command, "Open"))
				return BaseClass::OnCommand(command);
			VPANEL options = ivgui()->HandleToPanel(m_options);
			if (!options || m_dialog.Get())
				return;
			QualityDialog* dialog = new QualityDialog(options);
			m_dialog = dialog;
			dialog->DoModal();
		}

	private:
		HPanel m_base = 0;
		HPanel m_options = 0;
		HPanel m_advanced = 0;
		PHandle m_button;
		PHandle m_dialog;
	};
}

bool InstallQuality()
{
	// no quality settings with Direct3D 9
	if (!ConVarRef(automaticName, true).IsValid())
		return true;
	new QualityWatcher();
	return true;
}

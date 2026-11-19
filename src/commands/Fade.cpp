/*
Copyright (C) 2006-2007 Remon Sijrier 

This file is part of Traverso

Traverso is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA.

*/


#include "Fade.h"

#include "TAudioClip.h"
#include "TContextPointer.h"
#include <TViewPort.h>
#include <TFadeCurve.h>
#include <TRealTimeTransaction.h>
#include <TFadeCurveView.h>
#include <TSheet.h>
#include "TProjectManager.h"
#include "TInputEventDispatcher.h"
#include "Debugger.h"

static const float CURSOR_SPEED		= 75.0;
static const float RASTER_SIZE		= 0.05;

static float round_float( float f)
{
	return float(int(0.5 + f / RASTER_SIZE)) * RASTER_SIZE;
}

/********** FadeBend **********/
/******************************/

FadeBend::FadeBend(TFadeCurveView * fadeCurveView)
    : TCommand(fadeCurveView->get_fade())
    , m_fade(fadeCurveView->get_fade())
    , m_fv(fadeCurveView)
{
    m_canvasCursorFollowsMouseCursor = false;
    setText( (m_fade->get_fade_type() == TFadeCurve::FadeIn) ? tr("Fade In: bend") : tr("Fade Out: bend"));
}

FadeBend::FadeBend(TFadeCurve *fade, double val)
	: TCommand(fade)
	, m_fade(fade)
	, m_fv(nullptr)
{
	setText( (m_fade->get_fade_type() == TFadeCurve::FadeIn) ? tr("Fade In: bend") : tr("Fade Out: bend"));
	origBend = m_fade->get_bend_factor();
	newBend = val;
}

int FadeBend::begin_hold()
{
	PENTER;
	origY = m_contextPointer->on_first_input_event_y();
	oldValue = m_fade->get_bend_factor();
	newBend = origBend = oldValue;
	m_fv->set_holding(true);
	return 1;
}

int FadeBend::finish_hold()
{
	m_fv->set_holding(false);
	return 1;
}

int FadeBend::prepare_actions()
{
	return 1;
}

int FadeBend::do_action()
{
	TRealTimeTransaction transaction;
	m_fade->set_bend_factor(newBend, transaction);
	return 1;
}

int FadeBend::undo_action()
{
	TRealTimeTransaction transaction;
	m_fade->set_bend_factor(origBend, transaction);
	return 1;
}

void FadeBend::cancel_action()
{
	finish_hold();
	undo_action();
}

void FadeBend::set_cursor_shape(int useX, int useY)
{
	Q_UNUSED(useX);
	Q_UNUSED(useY);
	
    m_contextPointer->set_canvas_cursor_type(TContextPointer::CursorType::HoldUpDown);
}

int FadeBend::jog()
{
	int direction = (m_fade->get_fade_type() == TFadeCurve::FadeIn) ? 1 : -1;
	
	float dx = (float(origY - m_contextPointer->mouse_viewport_y()) / CURSOR_SPEED);

	TRealTimeTransaction transaction;

	if (m_fade->get_raster()) {
		float value = round_float(oldValue + dx * direction);
		m_fade->set_bend_factor(value, transaction);
	} else {
		m_fade->set_bend_factor(oldValue + dx * direction, transaction);
	}

	oldValue = m_fade->get_bend_factor();
	newBend = oldValue;
    m_contextPointer->set_canvas_cursor_data(QVariant::fromValue(QByteArray::number(newBend, 'f', 2)));
	
	origY = m_contextPointer->mouse_viewport_y();
	
	return 1;
}

/********** FadeStrength **********/
/******************************/

FadeStrength::FadeStrength(TFadeCurveView* fadeCurveView)
    : TCommand(fadeCurveView->get_fade())
    , m_fade(fadeCurveView->get_fade())
    , m_fv(fadeCurveView)
{
    m_canvasCursorFollowsMouseCursor = false;
    setText( (m_fade->get_fade_type() == TFadeCurve::FadeIn) ? tr("Fade In: strength") : tr("Fade Out: strength"));
}

FadeStrength::FadeStrength(TFadeCurve *fade, double val)
	: TCommand(fade)
	, m_fade(fade)
	, m_fv(nullptr)
{
	setText( (m_fade->get_fade_type() == TFadeCurve::FadeIn) ? tr("Fade In: strength") : tr("Fade Out: strength"));
	origStrength = m_fade->get_strength_factor();
	newStrength = val;
}

int FadeStrength::begin_hold()
{
	PENTER;
	origY = m_contextPointer->on_first_input_event_y();
	oldValue = m_fade->get_strength_factor();
	newStrength = origStrength = oldValue;
	m_fv->set_holding(true);
	return 1;
}

int FadeStrength::finish_hold()
{
	m_fv->set_holding(false);
	return 1;
}

int FadeStrength::prepare_actions()
{
	return 1;
}

int FadeStrength::do_action()
{
	TRealTimeTransaction transaction;
	m_fade->set_strength_factor(newStrength, transaction);
	return 1;
}

int FadeStrength::undo_action()
{
	TRealTimeTransaction transaction;
	m_fade->set_strength_factor(origStrength, transaction);
	return 1;
}

void FadeStrength::cancel_action()
{
	finish_hold();
	undo_action();
}

void FadeStrength::set_cursor_shape(int useX, int useY)
{
	Q_UNUSED(useX);
	Q_UNUSED(useY);
	
    m_contextPointer->set_canvas_cursor_type(TContextPointer::CursorType::HoldUpDown);
}

int FadeStrength::jog()
{
    float dy = float(origY - m_contextPointer->mouse_viewport_y()) / CURSOR_SPEED;

	TRealTimeTransaction transaction;

	if (m_fade->get_bend_factor() >= 0.5) {
		m_fade->set_strength_factor(oldValue + dy, transaction);
	} else {
		if (m_fade->get_raster()) {
			float value = round_float(oldValue + dy);
			m_fade->set_strength_factor(value, transaction);
		} else {
			m_fade->set_strength_factor(oldValue - dy, transaction);
		}
	}
	
	oldValue = m_fade->get_strength_factor();
	newStrength = oldValue;
    m_contextPointer->set_canvas_cursor_data(QVariant::fromValue(QByteArray::number(newStrength, 'f', 2)));
	origY = m_contextPointer->mouse_viewport_y();

	return 1;
}


/********** FadeMode **********/
/******************************/

FadeMode::FadeMode(TFadeCurve* fade, int oldMode, int newMode)
	: TCommand(fade)
	, m_fade(fade)
{
	setText( (m_fade->get_fade_type() == TFadeCurve::FadeIn) ? tr("Fade In: shape") : tr("Fade Out: shape"));

	m_newMode = newMode;
	m_oldMode = oldMode;
}

int FadeMode::prepare_actions()
{
	return 1;
}

int FadeMode::do_action()
{
	TRealTimeTransaction transaction;
	m_fade->set_mode(m_newMode, transaction);
	return 1;
}

int FadeMode::undo_action()
{
	TRealTimeTransaction transaction;
	m_fade->set_mode(m_oldMode, transaction);
	return 1;
}


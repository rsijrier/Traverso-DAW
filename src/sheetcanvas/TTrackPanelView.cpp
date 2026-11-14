/*
Copyright (C) 2005-2010 Remon Sijrier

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

#include <QGraphicsScene>
#include <QStyleOptionGraphicsItem>
#include <QFont>
#include <QMenu>
#include <QAction>
#include <QStringList>

#include "TCurveView.h"
#include "TConfig.h"
#include "TTrackPanelView.h"

#include <QFontMetricsF>
#include "TTrackLaneView.h"
#include "TAudioTrackView.h"
#include "TBusTrackView.h"
#include "TSheetView.h"
#include <TThemer.h>
#include "TTrackPanelViewPort.h"
#include <TAudioTrack.h>
#include "TTrackPanelView.h"
#include "TGain.h"
#include <TFaderCommand.h>
#include <TrackPan.h>
#include "TProject.h"
#include "TProjectManager.h"
#include "TSheet.h"
#include "TTrack.h"
#include "TMainWindow.h"
#include "TVUMeterView.h"
#include "TKnobView.h"
#include "TTextView.h"
		
#include <Debugger.h>

#define MICRO_HEIGHT 35
#define SMALL_HEIGHT 65



TTrackPanelView::TTrackPanelView(TTrackView* view)
        : TViewItem(nullptr, view)
{

    PENTERCONS;
    m_sv = view->get_sheetview();

    m_trackView = view;
	m_viewPort = m_sv->get_trackpanel_view_port();
    m_track = m_trackView->get_track();

    TTrack* track = m_track;
    m_infoLed = new TrackPanelLed(this, "E", [view]() { return view->edit_properties(); });
    m_soloLed = new TrackPanelLed(this, "S", [track]() { return track->solo(); });
    m_muteLed = new TrackPanelLed(this, "M", [track]() { return track->audio()->mute(); });
	m_panKnob = new TPanKnobView(this, m_track);
    m_gainKnob = new TGainKnobView(this, m_track);
    m_trackNameView = new TTextView(this);
    m_trackNameView->setText(m_track->get_name());

    LED_WIDTH = 21;
    LED_HEIGHT = 19;
    LED_SPACING = 8;

    m_infoLed->set_bounding_rect(QRectF(0, 0, LED_WIDTH, LED_HEIGHT));
	m_muteLed->set_bounding_rect(QRectF(0, 0, LED_WIDTH, LED_HEIGHT));
	m_soloLed->set_bounding_rect(QRectF(0, 0, LED_WIDTH, LED_HEIGHT));
    m_panKnob->set_width(LED_WIDTH);
    m_gainKnob->set_width(LED_WIDTH);

	m_ledViews.insert(1, m_infoLed);
    m_ledViews.insert(2, m_muteLed);
    m_ledViews.insert(3, m_soloLed);

    if (m_track->is_solo()) {
        m_soloLed->ison_changed(true);
    }
    if (m_track->audio()->is_muted()) {
        m_muteLed->ison_changed(true);
    }

    m_vuMeterView = new TVUMeterView(this, m_track);

    m_viewPort->scene()->addItem(this);

    INDENT = 10;
    PANEL_ITEM_SPACING = 16;
    VU_WIDTH = 10;
    LED_Y_POS = int(m_trackNameView->pos().y() + m_trackNameView->boundingRect().height()) + PANEL_ITEM_SPACING;
    VUMETER_Y_POS = LED_Y_POS + LED_HEIGHT + PANEL_ITEM_SPACING;

    connect(m_track, &TTrack::soloChanged, m_soloLed, &TrackPanelLed::ison_changed);
    connect(m_track->audio(), &TAudioProcessingNode::muteChanged, m_muteLed, &TrackPanelLed::ison_changed);

    connect(m_track, &TTrack::stateChanged, this, &TTrackPanelView::update_name);
    connect(m_track, &TTrack::activeContextChanged, this, &TTrackPanelView::active_context_changed);

    connect(themer(), &TThemer::themeLoaded, this, &TTrackPanelView::theme_config_changed);
}

TTrackPanelView::~TTrackPanelView( )
{
        PENTERDES;
}


void TTrackPanelView::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
        Q_UNUSED(widget);

        int xstart = int(option->exposedRect.x());
        int pixelcount = int(option->exposedRect.width());

        QRectF rect= option->exposedRect;
        // detect if only vu's are displayed, if so, do nothing.
        if (rect.left() > 180) {
//                printf("height, width: %f, %f\n", rect.height(), rect.width());
                return;
        }

        PENTER3;


        if (m_trackView->is_moving() || m_track->has_active_context()) {
                QColor color = themer()->get_color("Track:mousehover");
                painter->fillRect(boundingRect(), color);
        }



        if (m_trackView->m_topborderwidth > 0) {
                QColor color = themer()->get_color("Track:cliptopoffset");
                painter->fillRect(xstart, 0, pixelcount, m_trackView->m_topborderwidth, color);
        }

        if (m_trackView->m_bottomborderwidth > 0) {
                QColor color = themer()->get_color("Track:clipbottomoffset");
            painter->fillRect(xstart, m_trackView->get_total_height() - m_trackView->m_bottomborderwidth, pixelcount, m_trackView->m_bottomborderwidth, color);
        }

        painter->fillRect(m_viewPort->width() - 1, 0, 1, m_trackView->get_total_height() - 1, themer()->get_color("Track:clipbottomoffset"));
}

void TTrackPanelView::update_name()
{
        m_trackNameView->setText(m_track->get_name());
}

void TTrackPanelView::calculate_bounding_rect()
{
    prepareGeometryChange();
    m_boundingRect = QRectF(0, 0, m_viewPort->width(), m_trackView->get_total_height());
    layout_panel_items();
}

void TTrackPanelView::layout_panel_items()
{
    m_trackNameView->setPos(INDENT, 4);

    qreal height =  m_boundingRect.height();
    bool horizontalVuMeterViewPossible = height > (VUMETER_Y_POS + std::min(m_vuMeterView->boundingRect().height(), m_vuMeterView->boundingRect().width()));

    Qt::Orientation orientation = Qt::Orientation(config().get_property("Themer", "VUOrientation", Qt::Vertical).toInt());
    if (!horizontalVuMeterViewPossible) {
        orientation = Qt::Vertical;
    }
    m_vuMeterView->update_orientation(orientation);

    if (orientation == Qt::Vertical) {
        m_vuMeterView->set_bounding_rect(QRectF(0, 0, VU_WIDTH, height - 4));
        m_vuMeterView->setPos(m_boundingRect.width() - VU_WIDTH - 5, 2);
    } else {
        m_vuMeterView->set_bounding_rect(QRectF(0, 0, m_boundingRect.width() - INDENT * 2 - 3, 16));
        m_vuMeterView->setPos(INDENT, VUMETER_Y_POS);
    }

    int ledViewXPos = INDENT;
    for(TViewItem* ledView : m_ledViews) {
        ledView->setPos(ledViewXPos, LED_Y_POS);
        ledViewXPos += ledView->boundingRect().width() + LED_SPACING;
    }

    m_panKnob->setPos(ledViewXPos + m_spaceBeforePan + PANEL_ITEM_SPACING - LED_SPACING, LED_Y_POS);
    m_gainKnob->setPos(m_panKnob->pos().x() + m_panKnob->boundingRect().width() + LED_SPACING, LED_Y_POS);
}

void TTrackPanelView::theme_config_changed()
{
    layout_panel_items();
    for(TViewItem* ledViews : m_ledViews) {
        ledViews->update();
	}
}


TAudioTrackPanelView::TAudioTrackPanelView(TAudioTrackView* trackView)
        : TTrackPanelView(trackView)
{
	PENTERCONS;

    m_tv = trackView;
    TAudioTrack* track = trackView->get_track();
    m_recLed = new TrackPanelLed(this, "R", [track]() { return track->toggle_arm(); });
    m_recLed->set_bounding_rect(QRectF(0, 0, LED_WIDTH, LED_HEIGHT));

    m_ledViews.insert(4, m_recLed);

    if (m_tv->get_track()->armed()) {
        m_recLed->ison_changed(true);
    }

    connect(m_tv->get_track(), &TAudioTrack::armedChanged, m_recLed, &TrackPanelLed::ison_changed);

    // Room for the channels sign between the last button and the pan knob
    m_spaceBeforePan = LED_WIDTH + LED_SPACING;
}

TAudioTrackPanelView::~TAudioTrackPanelView( )
{
	PENTERDES;
}


void TAudioTrackPanelView::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
    TTrackPanelView::paint(painter, option, widget);

    // The track's channels: M or S in a circle (layout_panel_items())
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(KnobTextColour);
    painter->setBrush(themer()->get_color("TrackPanel:led:inactive"));
    painter->drawEllipse(m_channelsCircle);
    painter->setFont(themer()->get_font("TrackPanel:fontscale:led"));
    painter->drawText(m_channelsTextPos, m_channelsLetter);
    painter->restore();
}

void TAudioTrackPanelView::layout_panel_items()
{
    TTrackPanelView::layout_panel_items();

    // The channels circle, centred between the record button and the pan
    // knob; its letter centred on the letter's own outline (the font's line
    // height has room for descenders and sits a capital too high)
    const qreal lastButtonEnd = m_recLed->pos().x() + m_recLed->boundingRect().width();
    const qreal centreX = (lastButtonEnd + m_panKnob->pos().x()) / 2;
    m_channelsCircle = QRectF(centreX - LED_HEIGHT / 2.0, LED_Y_POS, LED_HEIGHT, LED_HEIGHT);
    m_channelsLetter = m_track->get_channel_count() == 1 ? QStringLiteral("M") : QStringLiteral("S");
    const QRectF outline = QFontMetricsF(themer()->get_font("TrackPanel:fontscale:led")).tightBoundingRect(m_channelsLetter);
    m_channelsTextPos = m_channelsCircle.center() - outline.center();
}


TBusTrackPanelView::TBusTrackPanelView(TBusTrackView* view)
        : TTrackPanelView(view)
{
        PENTERCONS;
}

TBusTrackPanelView::~TBusTrackPanelView( )
{
        PENTERDES;
}


void TBusTrackPanelView::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
        Q_UNUSED(widget);
        Q_UNUSED(option);

        int xstart = int(option->exposedRect.x());
        int pixelcount = int(option->exposedRect.width());

        QColor color = themer()->get_color("BusTrack:background");
        painter->fillRect(xstart, m_trackView->m_topborderwidth, pixelcount, m_trackView->m_height - m_trackView->m_bottomborderwidth, color);

        TTrackPanelView::paint(painter, option, widget);
}


void TBusTrackPanelView::layout_panel_items()
{
        TTrackPanelView::layout_panel_items();
}


TTrackLanePanelView::TTrackLanePanelView(TTrackLaneView* laneView)
	: TViewItem(laneView, laneView)
{
	PENTERCONS;
	m_laneView = laneView;
    set_ignore_context(true);
	setZValue(laneView->zValue() + 200);
}

TTrackLanePanelView::~TTrackLanePanelView( )
{
	PENTERDES;
}


void TTrackLanePanelView::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
	Q_UNUSED(widget);
	Q_UNUSED(option);

	QColor color = themer()->get_color("BusTrack:background");

    painter->save();
	painter->fillRect(m_boundingRect, color);

	painter->setPen(themer()->get_color("TrackPanel:text"));
	painter->setFont(themer()->get_font("TrackPanel:fontscale:name"));
	painter->drawText(20, 20, m_parentViewItem->get_name());


	painter->setPen(QColor(100, 100, 100, 100));
	int xpos = 50;
	int halfFontHeight = 5;
	int height = m_laneView->get_height() - TCurveView::BORDER_MARGIN;
	int topBorderMargin = TCurveView::BORDER_MARGIN / 2;

    int y = int( (1.0f - TGain::from_dB(0.0)) * height + topBorderMargin);
	int textY = y + halfFontHeight;
    painter->drawLine(QLineF(m_boundingRect.width() - 4, y, m_boundingRect.width(), y));
    painter->drawText(QPointF(m_boundingRect.width() - xpos, textY), "  0 dB");

    y = int( (1.0f - TGain::from_dB(-6.0f)) * height + topBorderMargin);
	textY = y + halfFontHeight;
    painter->drawLine(QLineF(m_boundingRect.width() - 4, y, m_boundingRect.width(), y));
    painter->drawText(QPointF(m_boundingRect.width() - xpos, textY), " - 6 dB");

    y = int( (1.0f - TGain::from_dB(-24.0f)) * height + topBorderMargin);
	textY = y + halfFontHeight;
    painter->drawLine(QLineF(m_boundingRect.width() - 4, y, m_boundingRect.width(), y));
    painter->drawText(QPointF(m_boundingRect.width() - xpos, textY), " -24 dB");
    painter->restore();
}

void TTrackLanePanelView::calculate_bounding_rect()
{
	prepareGeometryChange();
    m_boundingRect = QRectF(0, 0, 210, m_laneView->get_height());
}


TrackPanelGain::TrackPanelGain(TTrackPanelView *parent, TTrack *track)
        : TViewItem(parent, nullptr)
        , m_track(track)
{
}

void TrackPanelGain::paint( QPainter * painter, const QStyleOptionGraphicsItem * /*option*/, QWidget * widget )
{
	Q_UNUSED(widget);
        const int height = 6;

        QColor color = themer()->get_color("TrackPanel:slider:background");
        if (has_active_context()) {
                color = color.lighter(110);
        }


    int sliderWidth = int(m_boundingRect.width() - 75);
        float gain = m_track->audio()->get_gain();
    QString sgain = m_track->audio()->get_gain_db_string();
    float db = TGain::to_dB(gain);

	if (db < -60) {
		db = -60;
	}
    int sliderdbx =  int(sliderWidth - (sliderWidth*0.3)) - int( ( (-1 * db) / 60 ) * sliderWidth);
	if (sliderdbx < 0) {
		sliderdbx = 0;
	}
	if (db > 0) {
        sliderdbx =  int(sliderWidth*0.7) + int( ( db / 6 ) * (sliderWidth*0.3f));
	}

    int cr = (gain >= 1 ? 30 + int(100 * gain) : int(50 * gain));
    int cb = ( gain < 1 ? 150 + int(50 * gain) : abs(int(10 * gain)) );
	
	painter->save();
	
	painter->setPen(themer()->get_color("TrackPanel:text"));
	painter->setFont(themer()->get_font("TrackPanel:fontscale:gain"));
        painter->drawText(0, height + 1, "Gain");
        painter->fillRect(30, 0, sliderWidth, height, color);

        color = QColor(cr,0,cb);
        if (has_active_context()) {
        color = color.lighter(140);
	}

        painter->fillRect(31, 1, sliderdbx, height-1, m_gradient2D);
	painter->drawText(sliderWidth + 35, height, sgain);
	
        painter->setPen(themer()->get_color("TrackPanel:slider:border"));
        painter->drawRect(30, 0, sliderWidth, height);

        painter->restore();
}

void TrackPanelGain::set_width(int width)
{
	m_boundingRect = QRectF(0, 0, width, 9);
        load_theme_data();
}

void TrackPanelGain::load_theme_data()
{
        float zeroDB = 1.0f - 100.0f/115.0f;  // 0 dB position
        float msixDB = 1.0f -  80.0f/115.0f;  // -6 dB position
        float smooth = float(themer()->get_property("GainSlider:smoothfactor", 0.05).toDouble());

        m_gradient2D.setColorAt(0.0,           themer()->get_color("GainSlider:6db"));
        m_gradient2D.setColorAt(qreal(zeroDB-smooth), themer()->get_color("GainSlider:6db"));
        m_gradient2D.setColorAt(qreal(zeroDB+smooth), themer()->get_color("GainSlider:0db"));
        m_gradient2D.setColorAt(qreal(msixDB-smooth), themer()->get_color("GainSlider:0db"));
        m_gradient2D.setColorAt(qreal(msixDB+smooth), themer()->get_color("GainSlider:-6db"));
        m_gradient2D.setColorAt(1.0,           themer()->get_color("GainSlider:-60db"));


        m_gradient2D.setStart(QPointF(m_boundingRect.width() - 40, 0));
        m_gradient2D.setFinalStop(31, 0);

}

TCommand* TrackPanelGain::gain_increment()
{
        m_track->audio()->set_gain(m_track->audio()->get_gain() + 0.05f);
        return nullptr;
}

TCommand* TrackPanelGain::gain_decrement()
{
        m_track->audio()->set_gain(m_track->audio()->get_gain() - 0.05f);
        return nullptr;
}


TrackPanelLed::TrackPanelLed(TTrackPanelView* view, const QString& name, std::function<TCommand*()> toggle)
        : TViewItem(view, nullptr)
	, m_name(name)
	, m_toggle(std::move(toggle))
	, m_isOn(false)
{
}

void TrackPanelLed::paint(QPainter* painter, const QStyleOptionGraphicsItem * /*option*/, QWidget * widget )
{
	Q_UNUSED(widget);

	painter->save();
	
	painter->setRenderHint(QPainter::Antialiasing);
	
	if (m_isOn) {
		QColor background = themer()->get_color("TrackPanel:led:inactive");
		QColor color = themer()->get_color("TrackPanel:" + m_name + "led");
                if (has_active_context()) {
            color = color.lighter(150);
		}
		
		painter->setPen(color);
		painter->setBrush(background);
        painter->drawRect(m_boundingRect);

		painter->setFont(themer()->get_font("TrackPanel:fontscale:led"));
		
                QString shortString = m_name.left(1).toUpper();
                painter->drawText(m_boundingRect, Qt::AlignCenter, shortString);
	} else {
		QColor color = themer()->get_color("TrackPanel:led:inactive");
                if (has_active_context()) {
            color = color.lighter(150);
		}
		
		painter->setPen(themer()->get_color("TrackPanel:led:margin:inactive"));
		painter->setBrush(color);
        painter->drawRect(m_boundingRect);
		
		painter->setFont(themer()->get_font("TrackPanel:fontscale:led"));
		painter->setPen(themer()->get_color("TrackPanel:led:font:inactive"));

		if (m_name == "I") {
			painter->setPen(themer()->get_color("TrackPanel:led:margin:inactive"));
			painter->setBrush(QColor(255, 255, 255, 50));
            painter->drawRect(m_boundingRect);
			painter->setPen(themer()->get_color("TrackPanel:led:font:inactive"));
			painter->drawText(m_boundingRect, Qt::AlignCenter, m_name);
		} else {
			painter->drawText(m_boundingRect, Qt::AlignCenter, m_name);
		}
	}
	
	painter->restore();
	
}

void TrackPanelLed::set_bounding_rect(QRectF rect)
{
	prepareGeometryChange();
	m_boundingRect = rect;
}


void TrackPanelLed::ison_changed(bool isOn)
{
        m_isOn = isOn;
	update();
}

TCommand * TrackPanelLed::toggle()
{
    TCommand* com = m_toggle();

    Q_ASSERT(!com);

    return nullptr;
}

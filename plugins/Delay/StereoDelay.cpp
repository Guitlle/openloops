/*
 * stereodelay.cpp - defination of StereoDelay class.
 *
 * Copyright (c) 2014 David French <dave/dot/french3/at/googlemail/dot/com>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "StereoDelay.h"

#include "SampleFrame.h"

#include <algorithm>
#include <cmath>

namespace lmms
{


StereoDelay::StereoDelay( int maxTime, int sampleRate )
	: m_buffer( nullptr )
	, m_maxLength( maxTime * sampleRate )
	, m_length( static_cast<float>( m_maxLength ) )
	, m_writeIndex( 0 )
	, m_feedback( 0.0f )
	, m_maxTime( static_cast<float>( maxTime ) )
	, m_sampleRate( static_cast<float>( std::max( 1, sampleRate ) ) )
	, m_pingPong( false )
	, m_hpHz( 20.0f )
	, m_lpHz( 20000.0f )
	, m_hpAlpha( 0.0f )
	, m_lpAlpha( 1.0f )
	, m_hpState{ 0.0f, 0.0f }
	, m_hpPrevIn{ 0.0f, 0.0f }
	, m_lpState{ 0.0f, 0.0f }
{
	setSampleRate( sampleRate );
}




StereoDelay::~StereoDelay()
{
	if( m_buffer )
	{
		delete[] m_buffer;
	}
}


void StereoDelay::setFilterFrequencies( float hpHz, float lpHz )
{
	const float clampedHp = std::clamp( hpHz, 20.0f, 2000.0f );
	const float clampedLp = std::clamp( lpHz, 500.0f, 20000.0f );

	if( std::abs( clampedHp - m_hpHz ) > 0.1f )
	{
		m_hpHz = clampedHp;
		if( m_hpHz <= 20.5f )
		{
			m_hpAlpha = 0.0f;
		}
		else
		{
			const float rc = 1.0f / ( 2.0f * 3.14159265358979323846f * m_hpHz );
			const float dt = 1.0f / m_sampleRate;
			m_hpAlpha = rc / ( rc + dt );
		}
	}

	if( std::abs( clampedLp - m_lpHz ) > 0.1f )
	{
		m_lpHz = clampedLp;
		if( m_lpHz >= 19950.0f )
		{
			m_lpAlpha = 1.0f;
		}
		else
		{
			const float omega = 2.0f * 3.14159265358979323846f * m_lpHz / m_sampleRate;
			m_lpAlpha = std::clamp( 1.0f - std::exp( -omega ), 0.001f, 1.0f );
		}
	}
}




void StereoDelay::tick( SampleFrame& frame )
{
	m_writeIndex = ( m_writeIndex + 1 ) % m_maxLength;

	const float clampedLen = std::clamp( m_length, 0.0f, static_cast<float>( m_maxLength - 2 ) );
	const int lenInt = static_cast<int>( clampedLen );
	const float frac = clampedLen - static_cast<float>( lenInt );

	int readIdx0 = m_writeIndex - lenInt;
	if( readIdx0 < 0 ) { readIdx0 += m_maxLength; }
	int readIdx1 = readIdx0 - 1;
	if( readIdx1 < 0 ) { readIdx1 += m_maxLength; }

	const float lOut = m_buffer[readIdx0][0] + frac * ( m_buffer[readIdx1][0] - m_buffer[readIdx0][0] );
	const float rOut = m_buffer[readIdx0][1] + frac * ( m_buffer[readIdx1][1] - m_buffer[readIdx0][1] );

	// Feedback tone damping (HP + LP)
	float fbL = lOut;
	float fbR = rOut;
	if( m_hpAlpha > 0.0f )
	{
		const float yL = m_hpAlpha * ( m_hpState[0] + fbL - m_hpPrevIn[0] );
		const float yR = m_hpAlpha * ( m_hpState[1] + fbR - m_hpPrevIn[1] );
		m_hpPrevIn[0] = fbL;
		m_hpPrevIn[1] = fbR;
		m_hpState[0] = yL;
		m_hpState[1] = yR;
		fbL = yL;
		fbR = yR;
	}
	if( m_lpAlpha < 1.0f )
	{
		m_lpState[0] += m_lpAlpha * ( fbL - m_lpState[0] );
		m_lpState[1] += m_lpAlpha * ( fbR - m_lpState[1] );
		fbL = m_lpState[0];
		fbR = m_lpState[1];
	}

	if( m_pingPong )
	{
		// Classic mono-fed Ping-Pong: first tap enters L, then bounces L -> R -> L -> R
		const float monoIn = 0.5f * ( frame[0] + frame[1] );
		m_buffer[m_writeIndex][0] = monoIn + ( fbR * m_feedback );
		m_buffer[m_writeIndex][1] = fbL * m_feedback;
	}
	else
	{
		m_buffer[m_writeIndex][0] = frame[0] + ( fbL * m_feedback );
		m_buffer[m_writeIndex][1] = frame[1] + ( fbR * m_feedback );
	}

	frame[0] = lOut;
	frame[1] = rOut;
}






void StereoDelay::setSampleRate( int sampleRate )
{
	if( m_buffer )
	{
		delete[] m_buffer;
	}

	m_sampleRate = static_cast<float>( std::max( 1, sampleRate ) );
	const int bufferSize = std::max( 16, static_cast<int>( m_sampleRate * m_maxTime ) );
	m_maxLength = bufferSize;
	m_writeIndex = 0;
	m_buffer = new SampleFrame[bufferSize];
	for( int i = 0; i < bufferSize; i++ )
	{
		m_buffer[i][0] = 0.0f;
		m_buffer[i][1] = 0.0f;
	}
	m_hpState[0] = m_hpState[1] = 0.0f;
	m_hpPrevIn[0] = m_hpPrevIn[1] = 0.0f;
	m_lpState[0] = m_lpState[1] = 0.0f;

	// Recompute filter coefficients for the new sample rate
	const float hp = m_hpHz;
	const float lp = m_lpHz;
	m_hpHz = -1.0f;
	m_lpHz = -1.0f;
	setFilterFrequencies( hp, lp );
}


} // namespace lmms

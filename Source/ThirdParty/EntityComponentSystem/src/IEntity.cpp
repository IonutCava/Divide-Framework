
/*
	Author : Tobias Stein
	Date   : 3rd July, 2016
	File   : Entity.cpp
	
	Entity class.

	All Rights Reserved. (c) Copyright 2016.
*/

#include "IEntity.h"
#include "ComponentManager.h"

namespace ECS
{
	std::shared_mutex IEntity::s_ComponentManagerLock;

	DEFINE_STATIC_LOGGER(IEntity, "Entity");

	namespace
	{
		thread_local EntityConstructionScope* g_activeConstructionScope = nullptr;
	}

	EntityConstructionScope::EntityConstructionScope(EntityTypeId entityTypeId, EntityId entityId, ComponentManager* componentManager) noexcept :
		m_Previous(g_activeConstructionScope),
		m_EntityTypeId(entityTypeId),
		m_EntityId(entityId),
		m_ComponentManager(componentManager),
		m_Consumed(false)
	{
		g_activeConstructionScope = this;
	}

	EntityConstructionScope::~EntityConstructionScope()
	{
		g_activeConstructionScope = m_Previous;
	}

	IEntity::IEntity() :
		m_ComponentManagerInstance(nullptr),
		m_EntityID(INVALID_ENTITY_ID),
		m_Active(true)
	{}

	void IEntity::BindConstructionScope(EntityTypeId entityTypeId) noexcept
	{
		EntityConstructionScope* scope = g_activeConstructionScope;
		if (scope != nullptr && !scope->m_Consumed && scope->m_EntityTypeId == entityTypeId)
		{
			scope->m_Consumed = true;
			m_EntityID = scope->m_EntityId;
			m_ComponentManagerInstance = scope->m_ComponentManager;
		}
	}

	IEntity::~IEntity()
	{}

	void IEntity::SetActive(bool active)
	{
		if (this->m_Active == active)
			return;

		if (active == false)
		{
			this->OnDisable();
		}
		else
		{
			this->OnEnable();
		}

		this->m_Active = active;
	}

	void IEntity::RemoveAllComponents()
	{
		std::scoped_lock<std::shared_mutex> r_lock(s_ComponentManagerLock);
		this->m_ComponentManagerInstance->RemoveAllComponents(this->m_EntityID);
	}

	void IEntity::PassDataToAllComponents(const ECS::CustomEvent& evt)
	{
		std::shared_lock<std::shared_mutex> r_lock(s_ComponentManagerLock);
		this->m_ComponentManagerInstance->PassDataToAllComponents(this->m_EntityID, evt);
	}
}

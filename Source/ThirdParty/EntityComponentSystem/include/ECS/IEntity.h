///-------------------------------------------------------------------------------------------------
/// File:	include\IEntity.h.
///
/// Summary:	Base entity class containing no morte than entity id and state falgs.
///-------------------------------------------------------------------------------------------------

#pragma once
#ifndef ECS__I_ENTITY_H__
#define ECS__I_ENTITY_H__

#include "util/Handle.h"

namespace ECS
{
	using EntityTypeId						= TypeID;

	using EntityId							= util::Handle64;

	static const EntityId INVALID_ENTITY_ID = util::Handle64::INVALID_HANDLE;

	struct CustomEvent;

	template<class T, class ...P> T*   AddComponent(    ComponentManager*, EntityId, P&&... param );
	template<class T>             T*   GetComponent(    ComponentManager*, EntityId );
	template<class T>             void RemoveComponent( ComponentManager*, EntityId );

	class ComponentManager;

	// Supplies the entity id and component manager to the IEntity constructor running on this thread,
	// so they are initialised once the object is under construction. Consumed only by the Entity<E>
	// constructor whose type id matches, so unrelated entities created meanwhile cannot take it.
	// The previous scope is restored on destruction.
	class ECS_API EntityConstructionScope
	{
		friend class IEntity;

	public:

		EntityConstructionScope(EntityTypeId entityTypeId, EntityId entityId, ComponentManager* componentManager) noexcept;
		~EntityConstructionScope();

		EntityConstructionScope(const EntityConstructionScope&) = delete;
		EntityConstructionScope& operator=(const EntityConstructionScope&) = delete;

	private:

		EntityConstructionScope* m_Previous;
		EntityTypeId             m_EntityTypeId;
		EntityId                 m_EntityId;
		ComponentManager*        m_ComponentManager;
		bool                     m_Consumed;
	};

	class ECS_API IEntity
	{
		friend class EntityManager;

	private:

		ComponentManager*	m_ComponentManagerInstance;

	protected:

		DECLARE_STATIC_LOGGER

		

		EntityId				m_EntityID;		

		// if false, entity won't be updated
		bool					m_Active;
		static std::shared_mutex s_ComponentManagerLock;

		// Called by Entity<E>; adopts the pending EntityConstructionScope if it targets entityTypeId.
		void BindConstructionScope(EntityTypeId entityTypeId) noexcept;

	public:

		IEntity();
		virtual ~IEntity();

		template<class T>
		T* GetComponent() const
		{
			std::shared_lock<std::shared_mutex> r_lock(s_ComponentManagerLock);
			return ECS::GetComponent<T>( this->m_ComponentManagerInstance, this->m_EntityID );
		}

		template<class T, class ...P>
		T* AddComponent(P&&... param)
		{
			std::scoped_lock<std::shared_mutex > r_lock(s_ComponentManagerLock);
			return ECS::AddComponent<T>( this->m_ComponentManagerInstance, this->m_EntityID, std::forward<P>( param )... );
		}

		template<class T>
		void RemoveComponent()
		{
			std::scoped_lock<std::shared_mutex> r_lock(s_ComponentManagerLock);
			ECS::RemoveComponent<T>( this->m_ComponentManagerInstance, this->m_EntityID );
		}

		void RemoveAllComponents();

		void PassDataToAllComponents(const ECS::CustomEvent& evt);
		// COMPARE ENTITIES

		inline bool operator==(const IEntity& rhs) const { return this->m_EntityID == rhs.m_EntityID; }
		inline bool operator!=(const IEntity& rhs) const { return this->m_EntityID != rhs.m_EntityID; }
		inline bool operator==(const IEntity* rhs) const { return this->m_EntityID == rhs->m_EntityID; }
		inline bool operator!=(const IEntity* rhs) const { return this->m_EntityID != rhs->m_EntityID; }

		// ACCESORS
		virtual EntityTypeId GetStaticEntityTypeID() const = 0;
		
		inline EntityId GetEntityID() const { return this->m_EntityID; }
		
		void SetActive(bool active);

		inline bool IsActive() const { return this->m_Active; }

		virtual void OnEnable() {}
		virtual void OnDisable() {}
	};	

} // namespace ECS

#endif // ECS__I_ENTITY_H__